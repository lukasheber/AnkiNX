//! Times the JSON API commands the app calls most (deck list, deck overview,
//! study, Memory Forest), through the same C entry point the app uses, on a
//! copy of a collection. For finding what is slow on a big collection.
//!
//! Usage: cargo run --release --example api_bench -- <collection.anki2> [cards]
//!   cards: how many cards to answer (Good) in the study loop (default 20)
//!
//! The collection is copied into a temporary profile first: the original is
//! never opened or changed. Prints one line per command: runs, median, max (ms).

use std::ffi::CStr;
use std::ffi::CString;
use std::time::Instant;

use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn call(cmd: &str, args: &Value) -> Value {
    let c = CString::new(cmd).unwrap();
    let a = CString::new(args.to_string()).unwrap();
    unsafe {
        let out = ankinx_call(c.as_ptr(), a.as_ptr());
        let value: Value = serde_json::from_str(CStr::from_ptr(out).to_str().unwrap()).unwrap();
        ankinx_free(out);
        if let Some(e) = value.get("error") {
            panic!("{cmd} failed: {e}");
        }
        value["ok"].clone()
    }
}

/// Run `cmd` and return its result and how long it took, in ms.
fn timed(cmd: &str, args: &Value) -> (Value, f64) {
    let t = Instant::now();
    let v = call(cmd, args);
    (v, t.elapsed().as_secs_f64() * 1000.0)
}

struct Times(Vec<(String, Vec<f64>)>);

impl Times {
    fn add(&mut self, name: &str, ms: f64) {
        match self.0.iter_mut().find(|(n, _)| n == name) {
            Some((_, v)) => v.push(ms),
            None => self.0.push((name.into(), vec![ms])),
        }
    }

    fn print(&self) {
        println!("{:<28} {:>5} {:>10} {:>10}", "command", "runs", "median ms", "max ms");
        for (name, v) in &self.0 {
            let mut s = v.clone();
            s.sort_by(|a, b| a.partial_cmp(b).unwrap());
            println!("{:<28} {:>5} {:>10.1} {:>10.1}", name, s.len(), s[s.len() / 2], s[s.len() - 1]);
        }
    }
}

fn main() {
    let mut args = std::env::args().skip(1);
    let source = args.next().expect("usage: api_bench <collection.anki2> [cards]");
    let cards: usize = args.next().map_or(20, |n| n.parse().expect("a number of cards"));
    let dir = tempfile::tempdir().unwrap();
    std::fs::copy(&source, dir.path().join("collection.anki2")).expect("copying the collection");

    let mut t = Times(Vec::new());
    let (_, ms) = timed("init", &json!({ "base_dir": dir.path().to_string_lossy(), "langs": ["en"] }));
    t.add("init", ms);
    let (_, ms) = timed("open", &json!({}));
    t.add("open", ms);

    // The deck list: deck_tree + status on every refresh (the first deck_tree
    // of the day also works out the streak and pace).
    let mut tree = Value::Null;
    for i in 0..5 {
        let (v, ms) = timed("deck_tree", &json!({}));
        t.add(if i == 0 { "deck_tree (first of day)" } else { "deck_tree" }, ms);
        tree = v;
        let (_, ms) = timed("status", &json!({}));
        t.add("status", ms);
    }
    let decks = tree["decks"].as_array().cloned().unwrap_or_default();
    println!("{} decks", decks.len());

    // Memory Forest: worked out once, then the same page again until the
    // collection changes (the app asks on every deck list refresh).
    let look = json!({ "environment": "natural", "landscape": "lake", "landmark": "none",
                       "weather": "clear", "time": "golden_hour", "nature": "peaceful", "scenery": "golden_lake" });
    for i in 0..5 {
        let (page, ms) = timed("forest", &look);
        t.add(if i == 0 { "forest (worked out)" } else { "forest (unchanged)" }, ms);
        if i == 0 {
            println!("forest page: {} KB of JSON", page.to_string().len() / 1024);
        }
    }

    // The deck overview of the biggest top-level deck.
    let biggest = decks
        .iter()
        .filter(|d| d["level"] == 1)
        .max_by_key(|d| d["new"].as_i64().unwrap_or(0) + d["review"].as_i64().unwrap_or(0) + d["learn"].as_i64().unwrap_or(0));
    if let Some(deck) = biggest {
        let id = deck["id"].as_i64().unwrap();
        for _ in 0..3 {
            let (_, ms) = timed("deck_overview", &json!({ "deck_id": id }));
            t.add("deck_overview", ms);
        }
        call("select_deck", &json!({ "deck_id": id }));
        println!("studying {}", deck["name"]);
        // Choosing a deck saves the collection (its current deck), but nothing the forest
        // is grown from: the forest kept.
        let (_, ms) = timed("forest", &look);
        t.add("forest (after choosing a deck)", ms);
    }

    // Study: next_card, answer Good, as the reviewer does.
    let mut answered = 0;
    while answered < cards {
        let (card, ms) = timed("next_card", &json!({ "night_mode": false }));
        t.add("next_card", ms);
        if card["done"] == true {
            break;
        }
        let (_, ms) = timed("answer", &json!({ "ease": 3 }));
        t.add("answer", ms);
        answered += 1;
    }
    println!("answered {answered} cards");

    // Back on the deck list after studying: the forest has to be worked out again.
    let (_, ms) = timed("deck_tree", &json!({}));
    t.add("deck_tree (after study)", ms);
    let (_, ms) = timed("forest", &look);
    t.add("forest (after study)", ms);

    let (_, ms) = timed("close", &json!({}));
    t.add("close", ms);
    t.print();
}
