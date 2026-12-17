//! Scheduling parity with the desktop fork, in lockstep: the desktop (its
//! reviewer, through AnkiConnect) and the core (as the app calls it) study the
//! same deck of two copies of one collection side by side. At each step both
//! show their next card (the desktop's answer side, where its RWKV-Curve
//! buttons are), the card and the button labels are compared, and both get the
//! same rating. Deck counts are compared before and after.
//! Usage: rwkv_parity <data dir> <models dir> <deck> [steps]
//! (ANKICONNECT: the desktop's address, default 127.0.0.1:8765;
//!  PARITY_RATINGS: the ratings to cycle through, default 3,3,1,3,4,3,2,3;
//!  PARITY_KEEP_GOING=1: on a different card, both answer their own and go on;
//!  PROBE_SIZE / PROBE_SINGLE: the model, as rwkv_probe)

use std::collections::BTreeMap;
use std::ffi::CStr;
use std::ffi::CString;
use std::io::Read;
use std::io::Write;
use std::net::TcpStream;
use std::time::Duration;
use std::time::Instant;

use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn core(cmd: &str, args: Value) -> Value {
    let c_cmd = CString::new(cmd).unwrap();
    let c_args = CString::new(args.to_string()).unwrap();
    let value: Value = unsafe {
        let out = ankinx_call(c_cmd.as_ptr(), c_args.as_ptr());
        let value = serde_json::from_str(CStr::from_ptr(out).to_str().unwrap()).unwrap();
        ankinx_free(out);
        value
    };
    if value.get("ok").is_none() {
        panic!("core {cmd}: {value}");
    }
    value["ok"].clone()
}

fn desktop(action: &str, params: Value) -> Value {
    desktop_try(action, params).unwrap_or_else(|error| panic!("desktop {action}: {error}"))
}

fn desktop_try(action: &str, params: Value) -> Result<Value, String> {
    let address = std::env::var("ANKICONNECT").unwrap_or_else(|_| "127.0.0.1:8765".into());
    let body = json!({ "action": action, "version": 6, "params": params }).to_string();
    let mut stream = TcpStream::connect(&address).expect("AnkiConnect not reachable");
    stream.set_read_timeout(Some(Duration::from_secs(600))).unwrap();
    write!(
        stream,
        "POST / HTTP/1.1\r\nHost: {address}\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
        body.len()
    )
    .unwrap();
    let mut response = String::new();
    stream.read_to_string(&mut response).unwrap();
    let json = response.split_once("\r\n\r\n").map_or("", |(_, body)| body);
    let value: Value = serde_json::from_str(json).map_err(|_| response.clone())?;
    if !value["error"].is_null() {
        return Err(value["error"].to_string());
    }
    Ok(value["result"].clone())
}

/// deck id -> (full name, (new, learn, review)), for every deck.
fn core_counts() -> BTreeMap<i64, (String, (i64, i64, i64))> {
    let tree = core("deck_tree", json!({}));
    let decks = tree["decks"].as_array().cloned().unwrap_or_default();
    // The tree lists short names with levels; rebuild the full names.
    let mut path: Vec<String> = Vec::new();
    let mut out = BTreeMap::new();
    for deck in decks {
        let level = deck["level"].as_u64().unwrap_or(1) as usize;
        path.truncate(level.saturating_sub(1));
        path.push(deck["name"].as_str().unwrap_or_default().to_string());
        out.insert(
            deck["id"].as_i64().unwrap(),
            (
                path.join("::"),
                (
                    deck["new"].as_i64().unwrap_or(-1),
                    deck["learn"].as_i64().unwrap_or(-1),
                    deck["review"].as_i64().unwrap_or(-1),
                ),
            ),
        );
    }
    out
}

fn desktop_counts() -> BTreeMap<i64, (i64, i64, i64)> {
    let names = desktop("deckNames", json!({}));
    let stats = desktop("getDeckStats", json!({ "decks": names }));
    stats
        .as_object()
        .unwrap()
        .values()
        .map(|deck| {
            (
                deck["deck_id"].as_i64().unwrap(),
                (
                    deck["new_count"].as_i64().unwrap(),
                    deck["learn_count"].as_i64().unwrap(),
                    deck["review_count"].as_i64().unwrap(),
                ),
            )
        })
        .collect()
}

fn compare_counts(label: &str) -> bool {
    let ours = core_counts();
    let theirs = desktop_counts();
    let mut same = true;
    println!("COUNTS {label} (new/learn/review, core | desktop):");
    for (id, desk) in &theirs {
        // (decks under a collapsed parent: not in the core's list, counted in the parent's)
        let Some((name, core)) = ours.get(id).map(|(name, counts)| (name.as_str(), Some(counts))) else {
            continue;
        };
        let mark = if core == Some(desk) { " " } else { "≠" };
        same &= core == Some(desk);
        println!("  {mark} {name}: {:?} | {desk:?}", core);
    }
    for (id, (name, _)) in ours.iter().filter(|(id, _)| !theirs.contains_key(*id)) {
        println!("  ≠ {name} ({id}): only in the core");
        same = false;
    }
    same
}

/// Answers on the desktop as a key press does, through the parity add-on
/// (~/desk-cmd.json -> Reviewer._answerCard -> ~/desk-ack.json): AnkiConnect's
/// guiAnswerCard skips the reviewer path that feeds the answer to RWKV.
fn desktop_answer(ease: u8) -> Result<(), String> {
    desktop_command(json!({ "ease": ease }))
}

/// A command for the parity add-on (an answer, or {"action": "score",
/// "deck_id": id}: score the deck now into ~/desk-scores/now-<seq>.json).
fn desktop_command(mut command: Value) -> Result<(), String> {
    static SEQ: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
    let home = std::env::var("HOME").unwrap();
    let seq = SEQ.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    command["seq"] = json!(seq);
    let tmp = format!("{home}/desk-cmd.json.tmp");
    std::fs::write(&tmp, command.to_string()).unwrap();
    std::fs::rename(&tmp, format!("{home}/desk-cmd.json")).unwrap();
    let started = Instant::now();
    loop {
        if let Ok(text) = std::fs::read_to_string(format!("{home}/desk-ack.json")) {
            if let Ok(ack) = serde_json::from_str::<Value>(&text) {
                if ack["seq"] == json!(seq) {
                    return if ack["result"] == json!(true) { Ok(()) } else { Err(ack["result"].to_string()) };
                }
            }
        }
        if started.elapsed() > Duration::from_secs(20) {
            return Err("no acknowledgement within 20s".into());
        }
        std::thread::sleep(Duration::from_millis(50));
    }
}

/// How many times the desktop's RWKV trace (PARITY_TRACE, default
/// ~/desk-base/logs/rwkv-trace.jsonl) has logged an event.
fn trace_count(event: &str) -> usize {
    let path = std::env::var("PARITY_TRACE").unwrap_or_else(|_| {
        format!("{}/desk-base/logs/rwkv-trace.jsonl", std::env::var("HOME").unwrap())
    });
    let needle = format!("\"ev\":\"{event}\"");
    std::fs::read_to_string(path)
        .unwrap_or_default()
        .lines()
        .filter(|line| line.contains(&needle))
        .count()
}

fn wait_for(event: &str, beyond: usize, limit: Duration) -> bool {
    let started = Instant::now();
    while trace_count(event) <= beyond {
        if started.elapsed() > limit {
            return false;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    true
}

/// The desktop's shown card on its answer side, after its answer buttons were
/// computed: (card id, button labels).
fn desktop_card() -> Option<(i64, Vec<String>)> {
    // (a question just handed to the web view may ignore "show answer":
    // ask again until the answer buttons are computed)
    let states_before = trace_count("scheduling_states");
    let started = Instant::now();
    loop {
        let _ = desktop_try("guiShowAnswer", json!({}));
        if wait_for("scheduling_states", states_before, Duration::from_secs(2)) {
            break;
        }
        if started.elapsed() > Duration::from_secs(30) {
            println!("desktop: answer buttons not computed within 30s");
            return None;
        }
    }
    let card = desktop_try("guiCurrentCard", json!({})).ok()?;
    let labels = card["nextReviews"]
        .as_array()?
        .iter()
        .map(|label| label.as_str().unwrap_or_default().to_string())
        .collect();
    Some((card["cardId"].as_i64()?, labels))
}

fn core_card() -> Option<(i64, Vec<String>, Value)> {
    let card = core("next_card", json!({}));
    let id = card["card_id"].as_i64()?;
    let labels = card["buttons"]
        .as_array()
        .unwrap()
        .iter()
        .map(|label| label.as_str().unwrap_or_default().to_string())
        .collect();
    Some((id, labels, card["counts"].clone()))
}

/// Labels as each side writes them, compared without "<" and spaces.
fn normalize(labels: &[String]) -> Vec<String> {
    labels
        .iter()
        .map(|label| label.replace(['<', ' ', '\u{2068}', '\u{2069}'], ""))
        .collect()
}

fn main() {
    let mut args = std::env::args().skip(1);
    let dir = args.next().expect("usage: rwkv_parity <data dir> <models dir> <deck> [steps]");
    let models = args.next().expect("models dir");
    let deck_name = args.next().expect("deck");
    let steps: usize = args.next().map_or(30, |n| n.parse().unwrap());
    let ratings: Vec<u8> = std::env::var("PARITY_RATINGS")
        .unwrap_or_else(|_| "3,3,1,3,4,3,2,3".into())
        .split(',')
        .map(|r| r.trim().parse().unwrap())
        .collect();
    let keep_going = std::env::var_os("PARITY_KEEP_GOING").is_some();

    println!("desktop AnkiConnect {}", desktop("version", json!({})));
    core(
        "init",
        json!({
            "base_dir": dir, "langs": ["en"], "rwkv_models": models,
            "rwkv_single_model": std::env::var_os("PROBE_SINGLE").is_some(),
            "rwkv_size": std::env::var("PROBE_SIZE").unwrap_or_else(|_| "small".into()),
        }),
    );
    core("open", json!({}));
    let started = Instant::now();
    while core("rwkv_status", json!({}))["state"] == "loading" {
        assert!(started.elapsed() < Duration::from_secs(900));
        std::thread::sleep(Duration::from_secs(1));
    }
    println!("core RWKV {} after {:.1}s", core("rwkv_status", json!({})), started.elapsed().as_secs_f32());

    let mut counts_same = compare_counts("before");
    let tree = core("deck_tree", json!({}));
    let deck_id = tree["decks"]
        .as_array()
        .unwrap()
        .iter()
        .find(|deck| deck["name"] == deck_name.as_str())
        .unwrap_or_else(|| panic!("no top-level deck {deck_name}"))["id"]
        .clone();
    core("select_deck", json!({ "deck_id": deck_id }));
    // (the deck's first question is the first one shown from here)
    let mut questions = trace_count("question_shown");
    desktop("guiDeckReview", json!({ "name": deck_name }));

    let (mut same_cards, mut same_buttons, mut compared) = (0, 0, 0);
    for step in 0..steps {
        // Same timeline on both sides (the session inputs read times): the
        // core shows its card when the desktop shows its question, both
        // answer back to back.
        if !wait_for("question_shown", questions, Duration::from_secs(30)) {
            let ours = core_card();
            println!(
                "step {step}: desktop shows no new question within 30s; core: {:?}",
                ours.as_ref().map(|(id, labels, counts)| (id, labels, counts.to_string()))
            );
            if ours.is_some() {
                compared += 1;
            }
            break;
        }
        let ours = core_card();
        let theirs = desktop_card();
        let (Some((desk_id, desk_labels)), Some((core_id, core_labels, counts))) = (&theirs, &ours) else {
            println!("step {step}: core {:?} desktop {:?}: one side has no card", ours.as_ref().map(|o| o.0), theirs.as_ref().map(|t| t.0));
            break;
        };
        compared += 1;
        let card = desk_id == core_id;
        let buttons = normalize(desk_labels) == normalize(core_labels);
        same_cards += card as usize;
        same_buttons += (card && buttons) as usize;
        let rating = ratings[step % ratings.len()];
        println!(
            "step {step:>3} {} card {core_id} | {desk_id}  buttons {:?} | {:?}  counts {counts}  rate {rating}",
            if card && buttons { "  " } else { "≠ " },
            core_labels,
            desk_labels,
        );
        if !card && !keep_going {
            println!("different card: stopping (PARITY_KEEP_GOING=1 to go on)");
            break;
        }
        // Answer both, the desktop first (its timer runs from its question).
        questions = trace_count("question_shown");
        if let Err(error) = desktop_answer(rating) {
            println!("desktop did not take the answer ({error}): stopping");
            break;
        }
        core("answer", json!({ "ease": rating }));
    }
    // Both score the deck afresh at one instant (the core's queue scores
    // expire after 30s), for comparing the numbers without timing effects.
    let wait: u64 = std::env::var("PARITY_FRESH_WAIT").map_or(35, |w| w.parse().unwrap());
    if wait > 0 {
        println!("waiting {wait}s, then both score the deck at once");
        std::thread::sleep(Duration::from_secs(wait));
        // (reopened, the core has no scores cached)
        core("close", json!({}));
        core("open", json!({}));
        while core("rwkv_status", json!({}))["state"] == "loading" {
            std::thread::sleep(Duration::from_millis(200));
        }
        core("select_deck", json!({ "deck_id": deck_id }));
        let deck: i64 = deck_id.as_i64().unwrap();
        let (desk, core_card) = std::thread::scope(|scope| {
            let desk = scope.spawn(|| desktop_command(json!({ "action": "score", "deck_id": deck })));
            let core_card = core("next_card", json!({}));
            (desk.join().unwrap(), core_card)
        });
        println!("fresh scores: desktop {desk:?}, core next card {}", core_card["card_id"]);
    }
    counts_same &= compare_counts("after");
    println!(
        "RESULT steps={compared} same_card={same_cards} same_card_and_buttons={same_buttons} counts_same={counts_same}"
    );
    core("close", json!({}));
}
