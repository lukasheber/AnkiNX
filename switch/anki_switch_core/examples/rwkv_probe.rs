//! RWKV as the app runs it, on a PC: open (RWKV starts), wait until it is
//! ready, sync, then the study screen's calls, answering a few cards; prints
//! the backend's log (core.log) and RWKV's status at each step. For finding
//! why something seen on the console happens.
//! Usage: rwkv_probe <data dir> <models dir> [answers]
//! (<data dir> holds collection.anki2 and, to sync, the saved login sync.json)

use std::ffi::CStr;
use std::ffi::CString;
use std::time::Duration;
use std::time::Instant;

use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn call(cmd: &str, args: Value) -> Value {
    let started = Instant::now();
    let c_cmd = CString::new(cmd).unwrap();
    let c_args = CString::new(args.to_string()).unwrap();
    let value: Value = unsafe {
        let out = ankinx_call(c_cmd.as_ptr(), c_args.as_ptr());
        let value = serde_json::from_str(CStr::from_ptr(out).to_str().unwrap()).unwrap();
        ankinx_free(out);
        value
    };
    let text = value.to_string();
    println!("{cmd} ({:.2}s): {}", started.elapsed().as_secs_f32(), &text[..text.len().min(300)]);
    value
}

fn main() {
    let mut args = std::env::args().skip(1);
    let dir = args.next().expect("usage: rwkv_probe <data dir> <models dir> [answers]");
    let models = args.next().expect("models dir");
    let answers: usize = args.next().map_or(5, |n| n.parse().unwrap());
    // (PROBE_SINGLE=1: the desktop's "one model" opt-out; PROBE_SIZE=tiny)
    let single = std::env::var_os("PROBE_SINGLE").is_some();
    let size = std::env::var("PROBE_SIZE").unwrap_or_else(|_| "small".into());
    // (PROBE_FAST=0: the console's Faster next card off; PROBE_NO_SYNC=1)
    let fast = std::env::var("PROBE_FAST").map_or(true, |v| v != "0");
    call(
        "init",
        json!({ "base_dir": dir, "langs": ["en"], "rwkv_models": models, "rwkv_single_model": single, "rwkv_size": size, "rwkv_fast_next_card": fast }),
    );
    call("open", json!({}));
    let started = Instant::now();
    loop {
        let status = call("rwkv_status", json!({}));
        if status["ok"]["state"] != "loading" {
            break;
        }
        assert!(started.elapsed() < Duration::from_secs(900));
        std::thread::sleep(Duration::from_secs(2));
    }
    if std::env::var_os("PROBE_NO_SYNC").is_none() {
        call("sync", json!({}));
    }
    call("rwkv_status", json!({}));
    let tree = call("deck_tree", json!({}));
    // (PROBE_DECK: a top-level deck by name; else the first)
    let decks = tree["ok"]["decks"].as_array().cloned().unwrap_or_default();
    let wanted = std::env::var("PROBE_DECK").ok();
    let deck = decks
        .iter()
        .find(|d| wanted.as_deref().is_some_and(|name| d["name"] == name))
        .unwrap_or(&decks[0])["id"]
        .clone();
    call("status", json!({}));
    call("select_deck", json!({ "deck_id": deck }));
    // The card shown first and its buttons, in full (to compare with the
    // desktop's reviewer, as AnkiConnect's guiCurrentCard reports it).
    let first = call("next_card", json!({}));
    println!("FIRST card_id={} buttons={}", first["ok"]["card_id"], first["ok"]["buttons"]);
    for _ in 0..answers {
        let card = call("next_card", json!({}));
        if !card["ok"]["card_id"].is_i64() {
            break;
        }
        // (as the study screen does while the card is shown)
        call("rwkv_refresh", json!({}));
        call("answer", json!({ "ease": 3 }));
    }
    call("rwkv_status", json!({}));
    call("close", json!({}));
    let log = std::fs::read_to_string(std::path::Path::new(&dir).join("core.log")).unwrap_or_default();
    println!("---- core.log\n{log}");
}
