//! Syncing through the app's API with Anki's own sync server, run here, and a
//! second device (a plain Anki collection) on the same account.

use std::ffi::CStr;
use std::ffi::CString;
use std::net::IpAddr;
use std::net::Ipv4Addr;
use std::path::Path;
use std::time::Duration;
use std::time::Instant;

use anki::collection::Collection;
use anki::collection::CollectionBuilder;
use anki::prelude::*;
use anki::sync::http_server::default_ip_header;
use anki::sync::http_server::SimpleServer;
use anki::sync::http_server::SyncServerConfig;
use anki::sync::login::SyncAuth;
use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn call(cmd: &str, args: Value) -> Value {
    let c_cmd = CString::new(cmd).unwrap();
    let c_args = CString::new(args.to_string()).unwrap();
    unsafe {
        let out = ankinx_call(c_cmd.as_ptr(), c_args.as_ptr());
        let value = serde_json::from_str(CStr::from_ptr(out).to_str().unwrap()).unwrap();
        ankinx_free(out);
        value
    }
}

fn ok(cmd: &str, args: Value) -> Value {
    let v = call(cmd, args);
    assert!(v.get("ok").is_some(), "{cmd} failed: {v}");
    v["ok"].clone()
}

fn error_kind(cmd: &str, args: Value) -> String {
    call(cmd, args)["kind"].as_str().unwrap_or("no error").to_string()
}

/// The other device: opened for each step, as a computer would be.
struct Device<'a> {
    dir: &'a Path,
    auth: SyncAuth,
    runtime: &'a tokio::runtime::Runtime,
}

impl Device<'_> {
    fn open(&self) -> Collection {
        CollectionBuilder::new(self.dir.join("collection.anki2"))
            .set_media_paths(self.dir.join("collection.media"), self.dir.join("collection.mdb"))
            .build()
            .unwrap()
    }

    fn sync(&self, col: &mut Collection) {
        let client = reqwest::Client::new();
        self.runtime.block_on(col.normal_sync(self.auth.clone(), client)).unwrap();
    }

    fn sync_media(&self, col: &mut Collection) {
        let (manager, progress) = (col.media().unwrap(), col.new_progress_handler());
        let client = reqwest::Client::new();
        self.runtime.block_on(manager.sync_media(progress, self.auth.clone(), client, None)).unwrap();
    }
}

fn wait_for_media() {
    let start = Instant::now();
    loop {
        let status = ok("media_sync_status", json!({}));
        assert!(status["error"].is_null(), "{status}");
        if status["active"] == false {
            return;
        }
        assert!(start.elapsed() < Duration::from_secs(60), "the media sync hangs");
        std::thread::sleep(Duration::from_millis(50));
    }
}

#[test]
fn two_devices() {
    let dir = tempfile::tempdir().unwrap();
    let runtime = tokio::runtime::Builder::new_multi_thread().worker_threads(2).enable_all().build().unwrap();

    std::env::set_var("SYNC_USER1", "user:pass");
    let (addr, server) = runtime
        .block_on(SimpleServer::make_server(SyncServerConfig {
            host: IpAddr::V4(Ipv4Addr::LOCALHOST),
            port: 0,
            base_folder: dir.path().join("server"),
            ip_header: default_ip_header(),
        }))
        .unwrap();
    runtime.spawn(server);
    let endpoint = format!("http://{addr}/");

    // The app, logged in.
    let base = dir.path().join("console");
    std::fs::create_dir_all(&base).unwrap();
    ok("init", json!({ "base_dir": base, "langs": ["en"] }));
    ok("open", json!({}));
    let login = |password: &str| json!({ "username": "user", "password": password, "endpoint": endpoint });
    assert_eq!(error_kind("login", login("wrong")), "auth");
    assert_eq!(ok("login", login("pass"))["username"], "user");

    // The computer's collection goes up first.
    let saved: Value = serde_json::from_slice(&std::fs::read(base.join("sync.json")).unwrap()).unwrap();
    let auth: SyncAuth = anki_proto::sync::SyncAuth {
        hkey: saved["hkey"].as_str().unwrap().into(),
        endpoint: Some(endpoint.clone()),
        io_timeout_secs: None,
    }
    .try_into()
    .unwrap();
    let home = dir.path().join("computer");
    std::fs::create_dir_all(home.join("collection.media")).unwrap();
    let computer = Device { dir: &home, auth, runtime: &runtime };
    {
        let mut col = computer.open();
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        for i in 0..5 {
            let mut note = basic.new_note();
            note.set_field(0, format!("front {i}")).unwrap();
            note.set_field(1, "back").unwrap();
            col.add_note(&mut note, DeckId(1)).unwrap();
        }
        runtime.block_on(col.full_upload(computer.auth.clone(), reqwest::Client::new())).unwrap();
    }
    let required = ok("sync", json!({}))["required"].clone();
    assert!(required == "full_download" || required == "full_sync", "{required}");
    ok("full_sync", json!({ "upload": false }));
    wait_for_media();
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"][0]["new"], 5, "{decks}");
    assert_eq!(decks["streak"], 0);

    // Reviews of the last two days, done on the computer, and a picture. The
    // app has shown its deck list today already (it does before it syncs):
    // the streak must count them all the same.
    {
        let mut col = computer.open();
        let card: i64 = col.storage.db().query_row("select min(id) from cards", [], |r| r.get(0)).unwrap();
        let end = col.timing_today().unwrap().next_day_at.0;
        for days_ago in [1, 2] {
            let id = (end - days_ago * 86_400 - 3_600) * 1000;
            col.storage
                .db()
                .execute("insert into revlog values (?1, ?2, -1, 3, 1, 1, 2500, 4000, 1)", [id, card])
                .unwrap();
        }
        col.storage.db().execute("update col set mod = mod + 1000", []).unwrap();
        computer.sync(&mut col);
        col.media().unwrap().add_file("picture.png", b"a picture").unwrap();
        computer.sync_media(&mut col);
        col.close(None).unwrap();
    }
    assert_eq!(ok("sync", json!({}))["required"], "none");
    wait_for_media();
    assert_eq!(ok("deck_tree", json!({}))["streak"], 2, "after syncing in the last two days' reviews");
    assert_eq!(std::fs::read(base.join("collection.media/picture.png")).unwrap(), b"a picture");

    // A card studied here reaches the computer.
    ok("select_deck", json!({ "deck_id": 1 }));
    assert_eq!(ok("next_card", json!({}))["done"], false);
    ok("answer", json!({ "ease": 4 }));
    assert_eq!(ok("status", json!({}))["sync_needed"], "normal");
    assert_eq!(ok("sync", json!({}))["required"], "none");
    assert_eq!(ok("status", json!({}))["sync_needed"], "none");
    assert_eq!(ok("deck_tree", json!({}))["streak"], 3);
    {
        let mut col = computer.open();
        computer.sync(&mut col);
        let reviews: i64 = col.storage.db().query_row("select count() from revlog", [], |r| r.get(0)).unwrap();
        assert_eq!(reviews, 3);
        col.close(None).unwrap();
    }
    ok("shutdown", json!({}));
}
