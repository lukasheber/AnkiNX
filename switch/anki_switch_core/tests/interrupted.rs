//! What the console leaves when it goes off (or the app is closed) in the
//! middle of replacing a file, and what the next start makes of it. And
//! leeches, told each time.

use std::ffi::CStr;
use std::ffi::CString;
use std::path::Path;

use anki::collection::Collection;
use anki::collection::CollectionBuilder;
use anki::prelude::*;
use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn ok(cmd: &str, args: Value) -> Value {
    let c_cmd = CString::new(cmd).unwrap();
    let c_args = CString::new(args.to_string()).unwrap();
    let value: Value = unsafe {
        let out = ankinx_call(c_cmd.as_ptr(), c_args.as_ptr());
        let value = serde_json::from_str(CStr::from_ptr(out).to_str().unwrap()).unwrap();
        ankinx_free(out);
        value
    };
    assert!(value.get("ok").is_some(), "{cmd} failed: {value}");
    value["ok"].clone()
}

fn collection(base: &Path) -> Collection {
    CollectionBuilder::new(base.join("collection.anki2"))
        .set_media_paths(base.join("collection.media"), base.join("collection.mdb"))
        .build()
        .unwrap()
}

fn start(base: &Path) -> Value {
    ok("init", json!({ "base_dir": base, "langs": ["en"] }));
    ok("open", json!({}));
    ok("deck_tree", json!({}))["decks"][0].clone()
}

#[test]
fn next_start() {
    let dir = tempfile::tempdir().unwrap();
    let base = dir.path();
    let file = |name: &str| base.join(name);
    {
        let mut col = collection(base);
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        for i in 0..2 {
            let mut note = basic.new_note();
            note.set_field(0, format!("front {i}")).unwrap();
            col.add_note(&mut note, DeckId(1)).unwrap();
        }
        // A leech already (8 lapses, then 12), about to lapse for the 16th
        // time; the other isn't one, and lapses for the 3rd.
        let today = col.timing_today().unwrap().days_elapsed;
        let db = col.storage.db();
        let review = "update cards set type = 2, queue = 2, ivl = 10, factor = 2500, reps = 30, due = ?1";
        db.execute(review, [today]).unwrap();
        db.execute("update cards set lapses = iif(id = (select min(id) from cards), 15, 2)", []).unwrap();
        db.execute("update notes set tags = ' leech ' where id = (select nid from cards where lapses = 15)", []).unwrap();
        col.close(None).unwrap();
    }

    // The downloaded collection was whole and the old one gone: it is taken.
    std::fs::rename(file("collection.anki2"), file("collection.download")).unwrap();
    assert_eq!(start(base)["review"], 2);
    assert!(!file("collection.download").exists());
    ok("shutdown", json!({}));

    // The collection is there: leftovers go, also those of a backup.
    std::fs::write(file("collection.download"), "half of one").unwrap();
    std::fs::write(file("collection.restore"), "half of one").unwrap();
    let part = file("backups").join("backup-2026-01-02-03.04.05.colpkg.part");
    std::fs::write(&part, "half of one").unwrap();
    assert_eq!(start(base)["review"], 2);
    assert!(!file("collection.download").exists() && !file("collection.restore").exists());

    // Leeches are told each time Anki counts them (here 16), not only when
    // the tag is new; other lapses aren't.
    ok("select_deck", json!({ "deck_id": 1 }));
    let mut told = Vec::new();
    for _ in 0..2 {
        let front = ok("next_card", json!({}))["question"].as_str().unwrap().contains("front 0");
        let answered = ok("answer", json!({ "ease": 1 }));
        told.push((front, answered["leech"] == true, answered["suspended"] == true));
    }
    told.sort();
    let suspends = ok("deck_options", json!({ "deck_id": 1 }))["values"]["leech_action"] == "suspend";
    assert_eq!(told, [(false, false, false), (true, true, suspends)]);

    // The backup made on a change: the cut-off one goes with it.
    std::fs::remove_dir_all(file("backups")).unwrap();
    std::fs::create_dir_all(file("backups")).unwrap();
    std::fs::write(&part, "half of one").unwrap();
    ok("shutdown", json!({}));
    assert!(!part.exists());
    let backups = std::fs::read_dir(file("backups")).unwrap().count();
    assert_eq!(backups, 1);

    // Half a download and no collection (deleted by hand): not taken.
    std::fs::remove_file(file("collection.anki2")).unwrap();
    std::fs::write(file("collection.download"), "half of one").unwrap();
    assert_eq!(start(base)["review"], 0);
    ok("shutdown", json!({}));
}
