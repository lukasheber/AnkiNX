//! Host-side test of the JSON API, driven through the same C entry points the
//! Switch frontend uses. Run with switch/test_core_host.sh.
//! The API keeps global state, so everything runs in a single test.

use std::ffi::CStr;
use std::ffi::CString;

use anki::collection::CollectionBuilder;
use anki::config::StringKey;
use anki_switch_core::ankinx_call;
use anki_switch_core::ankinx_free;
use serde_json::json;
use serde_json::Value;

fn call(cmd: &str, args: Value) -> Value {
    let cmd = CString::new(cmd).unwrap();
    let args = CString::new(args.to_string()).unwrap();
    unsafe {
        let out = ankinx_call(cmd.as_ptr(), args.as_ptr());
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
    let v = call(cmd, args);
    v["kind"].as_str().unwrap_or_else(|| panic!("{cmd} unexpectedly succeeded: {v}")).into()
}

fn deck_id(decks: &Value, name: &str) -> i64 {
    decks["decks"]
        .as_array()
        .unwrap()
        .iter()
        .find(|d| d["name"] == name)
        .unwrap_or_else(|| panic!("deck {name} not in {decks}"))["id"]
        .as_i64()
        .unwrap()
}

#[test]
fn study_flow() {
    let dir = tempfile::tempdir().unwrap();
    let base = dir.path();

    // A collection like one copied from desktop: a nested deck with 3 notes.
    {
        let mut col = CollectionBuilder::new(base.join("collection.anki2"))
            .set_media_paths(base.join("collection.media"), base.join("collection.mdb"))
            .build()
            .unwrap();
        let deck = col.get_or_create_normal_deck("Spanish::Verbs").unwrap();
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        for (front, back) in [
            ("hablar [sound:hablar.mp3]", "to speak"),
            ("comer", "to eat <img src=\"comer.png\">"),
            ("vivir", "to live"),
        ] {
            let mut note = basic.new_note();
            note.set_field(0, front).unwrap();
            note.set_field(1, back).unwrap();
            col.add_note(&mut note, deck.id).unwrap();
        }
        col.close(None).unwrap();
    }

    assert_eq!(error_kind("deck_tree", json!({})), "not_initialized");
    let status = ok("init", json!({ "base_dir": base, "langs": ["en"] }));
    assert_eq!(status["collection_exists"], true);
    assert_eq!(status["open"], false);
    assert_eq!(error_kind("deck_tree", json!({})), "not_open");

    ok("open", json!({}));
    // Anki creates the implicit parent deck collapsed; expanding shows children.
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["studied_today"], "", "nothing studied yet");
    assert_eq!(decks["streak"], 0);
    let spanish = deck_id(&decks, "Spanish");
    if decks["decks"][0]["collapsed"] == true {
        assert_eq!(decks["decks"].as_array().unwrap().len(), 1);
        ok("set_collapsed", json!({ "deck_id": spanish, "collapsed": false }));
    }
    let decks = ok("deck_tree", json!({}));
    let verbs = deck_id(&decks, "Verbs");
    let verbs_entry = &decks["decks"].as_array().unwrap()[1];
    assert_eq!(verbs_entry["level"], 2);
    assert_eq!(verbs_entry["new"], 3);
    assert_eq!(decks["decks"][0]["has_children"], true);
    let overview = ok("deck_overview", json!({ "deck_id": verbs }));
    assert_eq!(overview["name"], "Spanish::Verbs");
    assert_eq!((overview["new"].clone(), overview["review"].clone()), (json!(3), json!(0)));
    assert_eq!((overview["description"].clone(), overview["filtered"].clone()), (json!(""), json!(false)));
    assert_eq!((overview["total_cards"].clone(), overview["total_new"].clone()), (json!(3), json!(3)));
    assert_eq!(error_kind("deck_overview", json!({ "deck_id": 12345 })), "no_deck");

    // Deck options: Anki's defaults, then a change read back and undone.
    // (Selecting a deck is undoable too: do it first.)
    ok("select_deck", json!({ "deck_id": verbs }));
    let options = ok("deck_options", json!({ "deck_id": verbs }));
    assert_eq!(options["preset"], "Default");
    assert_eq!(options["fsrs"], false);
    assert_eq!(options["custom_scheduling"], false);
    // Anki's texts without the line breaks of its translation files: only
    // paragraphs and list items start on a new line.
    for (key, label) in options["labels"].as_object().unwrap() {
        let text = label.as_str().unwrap_or_default().replace("\n\n", "").replace("\n• ", "");
        assert!(!text.contains('\n'), "{key}: {label}");
    }
    let values = &options["values"];
    assert_eq!(values["new_per_day"], 20);
    assert_eq!(values["learn_steps"], "1m 10m");
    assert_eq!(values["leech_action"], "tag");
    ok(
        "set_deck_options",
        json!({ "deck_id": verbs, "values": { "new_per_day": 5, "learn_steps": "30s 2h 1d", "bury_new": true } }),
    );
    let values = &ok("deck_options", json!({ "deck_id": verbs }))["values"];
    assert_eq!(values["new_per_day"], 5);
    assert_eq!(values["learn_steps"], "30s 2h 1d");
    assert_eq!(values["bury_new"], true);
    assert_eq!(values["answer_action"], "bury");
    ok(
        "set_deck_options",
        json!({ "deck_id": verbs, "values": { "answer_action": "good", "seconds_to_show_answer": 4.5, "show_timer": true } }),
    );
    let values = &ok("deck_options", json!({ "deck_id": verbs }))["values"];
    assert_eq!((values["answer_action"].clone(), values["seconds_to_show_answer"].clone()), (json!("good"), json!(4.5)));
    let timing = &ok("next_card", json!({}))["timing"];
    assert_eq!((timing["show_timer"].clone(), timing["answer_secs"].clone()), (json!(true), json!(4.5)));
    assert_eq!(ok("undo", json!({}))["undone"], true);
    for bad in [json!({ "learn_steps": "1x" }), json!({ "desired_retention": 1.5 }), json!({ "bogus": 1 })] {
        assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "values": bad })), "args");
    }
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(ok("deck_options", json!({ "deck_id": verbs }))["values"]["new_per_day"], 20);

    // Display order and Easy Days (the preset's), the load balancer and review
    // fuzz (collection-wide): read back, then undone together.
    let options = ok("deck_options", json!({ "deck_id": verbs }));
    assert_eq!(options["values"]["intraday_learning_mix"], 0);
    assert_eq!(options["values"]["easy_days"], json!([1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0]));
    // (with the fork's two note field orders, and the field names to gather by)
    assert_eq!(options["choices"]["new_gather_order"].as_array().unwrap().len(), 10);
    assert_eq!(options["choices"]["new_gather_field"][0]["value"], "");
    assert!(options["choices"]["new_gather_field"].as_array().unwrap().iter().any(|f| f["value"] == "Front"));
    assert_eq!(options["choices"]["suspended_order"].as_array().unwrap().len(), 3);
    assert_eq!((options["values"]["include_suspended"].clone(), options["values"]["rwkv_new_cards_ignore_minimum"].clone()), (json!(false), json!(false)));
    assert_eq!(options["fuzz_preview"][0], json!({ "interval": "3d", "default": "2-4d", "current": "2-4d" }));
    assert_eq!(options["labels"]["display_order"], "Display Order");
    ok(
        "set_deck_options",
        json!({
            "deck_id": verbs,
            "values": { "new_gather_order": 4, "intraday_learning_mix": 2, "review_order": 12,
                        "easy_days": [1, 1, 1, 0.75, 0.25, 0.5, 0],
                        "new_gather_field": "Front", "include_suspended": true, "suspended_order": 2,
                        "rwkv_new_cards_ignore_minimum": true },
            "load_balancer": !options["load_balancer"].as_bool().unwrap(),
            "review_fuzz_base": 2.0,
        }),
    );
    let changed = ok("deck_options", json!({ "deck_id": verbs }));
    let values = &changed["values"];
    assert_eq!((values["new_gather_order"].clone(), values["new_sort_order"].clone()), (json!(4), json!(0)));
    assert_eq!((values["intraday_learning_mix"].clone(), values["review_order"].clone()), (json!(2), json!(12)));
    assert_eq!(values["easy_days"], json!([1.0, 1.0, 1.0, 0.75, 0.25, 0.5, 0.0]));
    assert_eq!((values["new_gather_field"].clone(), values["include_suspended"].clone()), (json!("Front"), json!(true)));
    assert_eq!((values["suspended_order"].clone(), values["rwkv_new_cards_ignore_minimum"].clone()), (json!(2), json!(true)));
    assert_ne!(changed["load_balancer"], options["load_balancer"]);
    assert_eq!(changed["review_fuzz_base"], 2.0);
    assert_eq!(changed["fuzz_preview"][0]["current"], "1-5d");
    // (random cards: a sort order that would repeat another is refused)
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "values": { "new_sort_order": 4 } })), "args");
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "review_fuzz_base": 11 })), "args");
    assert_eq!(ok("undo", json!({}))["undone"], true);
    let restored = ok("deck_options", json!({ "deck_id": verbs }));
    assert_eq!(restored["values"]["intraday_learning_mix"], 0);
    assert_eq!(restored["values"]["include_suspended"], false);
    assert_eq!(restored["load_balancer"], options["load_balancer"]);

    // Presets, as the desktop's selector and Save menu: add, rename, clone,
    // switch, remove (the deck gets the one before it), then all undone.
    assert_eq!(restored["presets"], json!([{ "id": 1, "name": "Default", "use_count": 3, "label": "Default (used by 3 decks)" }]));
    // The deck's own limits and today's, over the preset's, each on its own;
    // and the two collection-wide switches of the limits.
    let limits = |set: Value| {
        ok("set_deck_options", json!({ "deck_id": verbs, "deck": set }));
        ok("deck_options", json!({ "deck_id": verbs }))["deck"].clone()
    };
    let deck = limits(json!({ "new_per_day": 0, "reviews_per_day_today": 7 }));
    assert_eq!((&deck["new_per_day"], &deck["new_per_day_today"]), (&json!(0), &Value::Null));
    assert_eq!((&deck["reviews_per_day"], &deck["reviews_per_day_today"]), (&Value::Null, &json!(7)));
    let deck = limits(json!({ "new_per_day": null, "reviews_per_day_today": null }));
    assert!(deck["new_per_day"].is_null() && deck["reviews_per_day_today"].is_null(), "{deck}");
    // (Anki keeps the last number, for its day only: another save must not
    // bring it back)
    assert!(limits(json!({ "new_per_day": null }))["reviews_per_day_today"].is_null());
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "deck": { "new_per_day": 10_000 } })), "args");
    assert_eq!(ok("deck_options", json!({ "deck_id": verbs }))["new_cards_ignore_review_limit"], false);
    ok("set_deck_options", json!({ "deck_id": verbs, "new_cards_ignore_review_limit": true, "apply_all_parent_limits": true }));
    let options = ok("deck_options", json!({ "deck_id": verbs }));
    assert_eq!((&options["new_cards_ignore_review_limit"], &options["apply_all_parent_limits"]), (&json!(true), &json!(true)));
    ok("set_deck_options", json!({ "deck_id": verbs, "new_cards_ignore_review_limit": false, "apply_all_parent_limits": false }));
    let preset = |action: Value| ok("set_deck_options", json!({ "deck_id": verbs, "preset": action }));
    let current = || ok("deck_options", json!({ "deck_id": verbs }));
    preset(json!({ "add": " Mine " }));
    let added = current();
    assert_eq!((added["preset"].clone(), added["deck_count"].clone()), (json!("Mine"), json!(1)));
    assert_eq!(added["values"]["new_per_day"], 20, "the defaults");
    preset(json!({ "rename": "Verbs" }));
    preset(json!({ "clone": "Verbs" }));
    let cloned = current();
    let name = cloned["preset"].as_str().unwrap().to_string();
    assert!(name.starts_with("Verbs") && name.len() > 5, "a name in use gets the time: {name}");
    let names: Vec<&str> = cloned["presets"].as_array().unwrap().iter().map(|p| p["name"].as_str().unwrap()).collect();
    assert_eq!(names, ["Default", "Verbs", name.as_str()]);
    preset(json!({ "select": 1 }));
    assert_eq!(current()["preset"], "Default");
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "preset": { "remove": true } })), "args");
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "preset": { "select": 999 } })), "args");
    assert_eq!(error_kind("set_deck_options", json!({ "deck_id": verbs, "preset": { "add": "  " } })), "args");
    preset(json!({ "select": cloned["preset_id"] }));
    preset(json!({ "remove": true }));
    let after = current();
    assert_eq!(after["preset"], "Verbs", "the one before it");
    assert_eq!(after["presets"].as_array().unwrap().len(), 2);
    for _ in 0..6 {
        assert_eq!(ok("undo", json!({}))["undone"], true);
    }
    assert_eq!(current()["presets"].as_array().unwrap().len(), 1);
    assert_eq!(current()["preset"], "Default");

    // Custom study: two new cards in a "Custom Study Session" deck, undone.
    let defaults = ok("custom_study_defaults", json!({ "deck_id": verbs }));
    assert_eq!(defaults["available_new"], 3, "{defaults}"); // the deck's new cards
    let session = ok("custom_study", json!({ "deck_id": verbs, "kind": "cram_new", "value": 2 }));
    assert_eq!(session["name"], "Custom Study Session");
    // (Building it makes it the current deck, as in Anki.)
    assert_eq!(ok("next_card", json!({}))["counts"]["new"], 2);
    assert_eq!(ok("deck_overview", json!({ "deck_id": session["deck_id"] }))["filtered"], true);
    assert_eq!(error_kind("custom_study", json!({ "deck_id": verbs, "kind": "bogus", "value": 1 })), "args");
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(error_kind("deck_overview", json!({ "deck_id": session["deck_id"] })), "no_deck");
    ok("select_deck", json!({ "deck_id": verbs }));

    // Study.
    ok("select_deck", json!({ "deck_id": verbs }));
    let card = ok("next_card", json!({ "night_mode": true }));
    assert_eq!(card["done"], false);
    assert_eq!(card["counts"]["new"], 3);
    assert_eq!(card["queue"], "New");
    assert_eq!(card["buttons"].as_array().unwrap().len(), 4);
    for label in card["buttons"].as_array().unwrap() {
        let label = label.as_str().unwrap();
        assert!(!label.contains(['\u{2068}', '\u{2069}']), "bidi marks in {label:?}");
        assert!(label.chars().any(|c| c.is_ascii_digit()), "{label:?}");
    }
    assert!(card["body_class"].as_str().unwrap().contains("nightMode"));
    assert!(card["css"].as_str().unwrap().contains(".card"));
    let question = card["question"].as_str().unwrap();
    assert!(question.contains("hablar"), "{question}");
    assert!(question.contains(r#"href="playsound:q:0""#), "{question}");
    assert!(!question.contains("[sound:"), "{question}");
    assert_eq!(card["question_av"][0], json!({ "kind": "sound", "file": "hablar.mp3" }));
    assert!(card["answer"].as_str().unwrap().contains("to speak"));
    let first_card = card["card_id"].as_i64().unwrap();
    // No custom scheduling code; the states it would run on, as Anki's page has them.
    assert_eq!(card["custom_scheduling"], "");
    let states = &card["scheduling"]["states"];
    assert_eq!(states["current"]["customData"], "", "{states}");
    assert_eq!(states["again"]["normal"]["learning"]["scheduledSecs"], 60, "{states}");
    assert_eq!(card["scheduling"]["context"]["deckName"], "Spanish::Verbs");

    // Memory Forest: no study yet, no tree.
    let look = json!({ "environment": "natural", "landscape": "lake", "landmark": "none",
                       "weather": "clear", "time": "golden_hour" });
    assert_eq!(ok("forest", look.clone())["stats"]["trees"], 0);

    ok("answer", json!({ "ease": 3 }));
    assert_eq!(error_kind("answer", json!({ "ease": 3 })), "no_card");
    // A card learned today: a seedling, in the scenery asked for.
    let forest = ok("forest", look.clone());
    assert_eq!(forest["stats"]["trees"], 1);
    assert_eq!(forest["trees"][0]["ago"], 0);
    assert_eq!(forest["trees"][0]["stage"], 0);
    assert_eq!(forest["mood"]["environment"], "natural");
    // Asked again with nothing changed: the same page (kept, not worked out again).
    let again = ok("forest", look.clone());
    assert_eq!(again["trees"], forest["trees"]);
    assert_eq!(again["stats"], forest["stats"]);
    assert_eq!(error_kind("forest", json!({})), "args");
    // Its deck left out (with its parent): no tree; the decks by their full names.
    let names = ok("deck_names", json!({}));
    assert_eq!(deck_id(&names, "Spanish::Verbs"), verbs);
    let mut without = look.clone();
    without["excluded"] = json!([spanish]);
    assert_eq!(ok("forest", without.clone())["stats"]["trees"], 0);
    // (a start date to come is today, as in the add-on)
    without["excluded"] = json!([]);
    without["ignore_before"] = json!("2999-01-01");
    assert_eq!(ok("forest", without)["stats"]["trees"], 1);
    // Never synced: Anki's offline check can't tell, and reports no changes.
    assert_eq!(ok("status", json!({}))["sync_needed"], "none");
    let card = ok("next_card", json!({}));
    assert_ne!(card["card_id"].as_i64().unwrap(), first_card);
    assert_eq!(card["counts"]["new"], 2);
    assert!(!card["body_class"].as_str().unwrap().contains("nightMode"));

    // Undo puts the first card back.
    assert_eq!(ok("undo", json!({}))["undone"], true);
    let card = ok("next_card", json!({}));
    assert_eq!(card["card_id"].as_i64().unwrap(), first_card);
    assert_eq!(card["counts"]["new"], 3);
    // The forest follows (it is kept until the collection changes, and undo
    // is a change, back to how it was before): no tree again.
    assert_eq!(ok("forest", look.clone())["stats"]["trees"], 0);
    // Redo answers it again; undo once more for the checks below.
    assert_eq!(ok("redo", json!({}))["redone"], true);
    assert_eq!(ok("next_card", json!({}))["counts"]["new"], 2);
    assert_eq!(ok("forest", look.clone())["stats"]["trees"], 1);
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(ok("forest", look.clone())["stats"]["trees"], 0);
    let card = ok("next_card", json!({}));
    assert_eq!(card["card_id"].as_i64().unwrap(), first_card);
    assert_eq!(error_kind("answer", json!({ "ease": 7 })), "args");

    // Card menu: flag and mark show on the card; card info.
    let cid = card["card_id"].as_i64().unwrap();
    assert_eq!((card["flag"].clone(), card["marked"].clone()), (json!(0), json!(false)));
    ok("card_action", json!({ "card_id": cid, "action": "flag", "flag": 3 }));
    let marked = ok("card_action", json!({ "card_id": cid, "action": "toggle_mark" }));
    assert_eq!(marked["marked"], true);
    let card = ok("next_card", json!({}));
    assert_eq!(card["card_id"], cid);
    assert_eq!((card["flag"].clone(), card["marked"].clone()), (json!(3), json!(true)));
    let info = ok("card_info", json!({ "card_id": cid }));
    assert_eq!(info["deck"], "Spanish::Verbs");
    assert_eq!(info["notetype"], "Basic");
    assert_eq!(info["reviews"], 0);
    assert!(info["revlog"].as_array().unwrap().is_empty(), "{info}");
    assert!(info["added"].as_i64().unwrap() > 0);
    // Actions that take the card out of today's queue; each one is undoable.
    for action in ["bury_card", "bury_note", "suspend_card", "suspend_note", "set_due_date"] {
        ok("card_action", json!({ "card_id": cid, "action": action, "days": "3" }));
        let next = ok("next_card", json!({}));
        assert_ne!(next["card_id"], cid, "{action} left the card in the queue");
        assert_eq!(next["counts"]["new"], 2, "{action}");
        assert_eq!(ok("undo", json!({}))["undone"], true);
        assert_eq!(ok("next_card", json!({}))["card_id"], cid, "undo {action}");
    }
    ok("card_action", json!({ "card_id": cid, "action": "forget" }));
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(error_kind("card_action", json!({ "card_id": cid, "action": "bogus" })), "args");
    assert_eq!(error_kind("card_action", json!({ "card_id": 1, "action": "flag", "flag": 1 })), "no_card");
    // Undo the mark, then the flag.
    ok("undo", json!({}));
    ok("undo", json!({}));
    let card = ok("next_card", json!({}));
    assert_eq!((card["flag"].clone(), card["marked"].clone()), (json!(0), json!(false)));
    let answered = ok("answer", json!({ "ease": 3 }));
    assert_eq!((answered["leech"].clone(), answered["suspended"].clone()), (json!(false), json!(false)));
    assert_eq!(ok("undo", json!({}))["undone"], true);

    // Undo stays in the study session: another deck studied, its undo stops at its start (the
    // deck chosen stays chosen: the reviewer would carry on in this one, with its reviews).
    let default = deck_id(&ok("deck_names", json!({})), "Default");
    ok("select_deck", json!({ "deck_id": default }));
    assert_eq!(ok("undo", json!({}))["undone"], false);
    assert_eq!(ok("next_card", json!({}))["done"], true, "still in Default");
    // Back in this deck, a new session: its card answered and undone, then no further.
    ok("select_deck", json!({ "deck_id": verbs }));
    ok("next_card", json!({}));
    ok("answer", json!({ "ease": 3 }));
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(ok("undo", json!({}))["undone"], false);
    assert_eq!(ok("next_card", json!({}))["counts"]["new"], 3);
    // (redo still has what was undone)
    assert_eq!(ok("redo", json!({}))["redone"], true);
    assert_eq!(ok("undo", json!({}))["undone"], true);

    // Finish the deck: Easy graduates new cards out of today's queue.
    let mut answered = 0;
    loop {
        let card = ok("next_card", json!({}));
        if card["done"] == true {
            let congrats = &card["congrats"];
            assert_eq!(congrats["learn_remaining"], 0, "{card}");
            assert_eq!(congrats["secs_until_next_learn"], Value::Null, "{card}");
            assert_eq!(congrats["new_limit_reached"], false, "{card}");
            assert_eq!(congrats["buried"], false, "{card}");
            let studied = card["studied_today"].as_str().unwrap_or_default();
            assert!(studied.starts_with("Studied ") && studied.contains("today"), "{card}");
            assert!(!studied.contains('\n'), "{card}");
            break;
        }
        ok("answer", json!({ "ease": 4 }));
        answered += 1;
        assert!(answered < 20, "deck never finished");
    }
    assert_eq!(answered, 3);
    let tree = ok("deck_tree", json!({}));
    assert_eq!(tree["streak"], 1, "studied today, never before");
    assert_eq!(tree["secs_per_card"], 0.0, "too few reviews for an estimate");
    let studied = tree["studied_today"].as_str().unwrap_or_default().to_string();
    assert!(studied.starts_with("Studied ") && studied.contains("today"), "{studied}");

    // Browser: the deck's cards by sort field, a preview, suspend/unsuspend.
    let found = ok("browse", json!({ "search": "deck:Spanish::Verbs" }));
    assert_eq!(found["total"], 3);
    let texts: Vec<&str> = found["cards"].as_array().unwrap().iter().map(|c| c["text"].as_str().unwrap()).collect();
    assert!(texts[0] == "comer" && texts[1].starts_with("hablar") && texts[2] == "vivir", "{found}");
    let cid = found["cards"][0]["card_id"].as_i64().unwrap();
    let preview = ok("preview_card", json!({ "card_id": cid }));
    assert!(preview["answer"].as_str().unwrap().contains("to eat"), "{preview}");
    assert!(preview["question"].as_str().unwrap().contains("comer"), "for the answer's scripts: {preview}");
    ok("card_action", json!({ "card_id": cid, "action": "suspend_card" }));
    assert_eq!(ok("browse", json!({ "search": "is:suspended" }))["cards"][0]["suspended"], true);
    ok("card_action", json!({ "card_id": cid, "action": "unsuspend" }));
    assert_eq!(ok("browse", json!({ "search": "is:suspended" }))["total"], 0);

    // Statistics: the three answers show today, in the heatmap's last day and
    // as cards due later (Easy graduated them).
    for args in [json!({ "deck_id": verbs }), json!({})] {
        let stats = ok("stats", args);
        assert_eq!(stats["today"]["answers"], 3, "{stats}");
        assert_eq!(stats["heatmap"].as_array().unwrap().last(), Some(&json!(3)));
        assert_eq!(stats["rollover_hour"], 4, "the heatmap's dates follow it");
        assert_eq!(stats["forecast"].as_array().unwrap().len(), 31);
        let due_later: u64 = stats["forecast"].as_array().unwrap().iter().map(|n| n.as_u64().unwrap()).sum();
        assert_eq!(due_later, 3, "{stats}");
        assert_eq!(stats["cards"]["new"], 0);
        let studied = stats["studied_today"].as_str().unwrap();
        // (on one line: the statistics draw it as it is)
        assert!(studied.contains('3') && !studied.contains(['\u{2068}', '\u{2069}', '\n']), "{stats}");
        // A heatmap day's cards, as Anki's calendar searches them.
        let today = format!("{} \"prop:rated=0\"", stats["search"].as_str().unwrap());
        assert_eq!(ok("browse", json!({ "search": today }))["total"], 3, "{stats}");
    }
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"][1]["new"], 0);

    // Collapsing a deck hides its children.
    ok("set_collapsed", json!({ "deck_id": spanish, "collapsed": true }));
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"].as_array().unwrap().len(), 1);
    assert_eq!(decks["decks"][0]["collapsed"], true);

    // Sync needs a login; nothing touches the network here.
    assert_eq!(error_kind("sync", json!({})), "auth");
    assert_eq!(ok("media_sync_status", json!({}))["active"], false);
    let progress = ok("media_sync_progress", json!({}));
    assert_eq!(progress["active"], false);
    assert!(progress["percent"].is_null(), "{progress}");
    assert!(progress["files"].is_null() || progress["files"] == 0, "{progress}");
    assert_eq!(error_kind("bogus", json!({})), "unknown_command");

    // Closing backs up the changed collection, then reopening keeps the reviews.
    ok("close", json!({}));
    let backups: Vec<_> = std::fs::read_dir(base.join("backups"))
        .unwrap()
        .map(|e| e.unwrap().path())
        .collect();
    assert_eq!(backups.len(), 1, "expected a backup on close: {backups:?}");
    // Anki's own importer restores it. (Not under the Horizon emulator: the
    // importer itself reopens a temp file it holds open, which Horizon refuses.)
    let emulated = std::env::var("LD_PRELOAD").is_ok_and(|v| v.contains("horizon_emu"));
    if !emulated {
        let restored = dir.path().join("restored");
        std::fs::create_dir_all(restored.join("media")).unwrap();
        let progress = CollectionBuilder::new(restored.join("scratch.anki2"))
            .build()
            .unwrap()
            .new_progress_handler();
        anki::import_export::package::import_colpkg(
            backups[0].to_str().unwrap(),
            restored.join("collection.anki2").to_str().unwrap(),
            &restored.join("media"),
            &restored.join("media.db"),
            progress,
        )
        .expect("backup restores");
        let mut col = CollectionBuilder::new(restored.join("collection.anki2")).build().unwrap();
        assert!(!col.search_cards("", anki::search::SortMode::NoOrder).unwrap().is_empty());
    }
    ok("open", json!({}));
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"][0]["collapsed"], true);

    // Maintenance: Check Database, a backup on demand, restoring a backup.
    let checked = ok("check_database", json!({}));
    assert!(checked["message"].as_str().is_some_and(|m| !m.is_empty()), "{checked}");
    ok("backup_now", json!({}));
    let list = ok("list_backups", json!({}));
    let names = list["backups"].as_array().unwrap();
    assert!(!names.is_empty(), "{list}");
    assert!(names[0]["label"].as_str().unwrap().starts_with("20"), "{list}");
    let backup = names[0]["name"].as_str().unwrap().to_string();
    ok("set_collapsed", json!({ "deck_id": spanish, "collapsed": false }));
    ok("restore_backup", json!({ "name": backup }));
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"][0]["collapsed"], true, "the backup's state");
    // The restore marks the schema changed (a full sync next time); this
    // collection never synced, which rslib reports as "none" regardless.
    assert_eq!(ok("status", json!({}))["sync_needed"], "none");
    assert_eq!(error_kind("restore_backup", json!({ "name": "../collection.anki2" })), "args");

    // App exit: closes the collection and stops the runtime; init starts over.
    ok("shutdown", json!({}));
    assert_eq!(error_kind("status", json!({})), "not_initialized");
    ok("shutdown", json!({})); // idempotent
    let status = ok("init", json!({ "base_dir": base, "langs": ["en"] }));
    assert_eq!(status["open"], false);
    ok("shutdown", json!({}));

    // A collection saved in WAL mode (as AnkiWeb sends it on a full download,
    // or as Anki desktop leaves it) opens, although SQLite is built without WAL.
    let col_path = base.join("collection.anki2");
    let mut data = std::fs::read(&col_path).unwrap();
    data[18] = 2;
    data[19] = 2;
    std::fs::write(&col_path, data).unwrap();
    ok("init", json!({ "base_dir": base, "langs": ["en"] }));
    ok("open", json!({}));
    let decks = ok("deck_tree", json!({}));
    assert_eq!(decks["decks"].as_array().unwrap().len(), 1);
    ok("shutdown", json!({}));

    // {{type:Back}} cards: an answer box instead of "[[type:Back]]", and Anki's
    // comparison of the typed answer on the answer side.
    let typing = dir.path().join("typing");
    std::fs::create_dir_all(&typing).unwrap();
    {
        let mut col = CollectionBuilder::new(typing.join("collection.anki2"))
            .set_media_paths(typing.join("collection.media"), typing.join("collection.mdb"))
            .build()
            .unwrap();
        let deck = col.get_or_create_normal_deck("Typing").unwrap();
        let notetype = col.get_notetype_by_name("Basic (type in the answer)").unwrap().unwrap();
        let mut note = notetype.new_note();
        note.set_field(0, "to speak").unwrap();
        note.set_field(1, "hablar").unwrap();
        col.add_note(&mut note, deck.id).unwrap();
        // {{type:ci:Back}} (Anki 26.11): compared ignoring case.
        let mut ci = (*notetype).clone();
        ci.id = anki::notetype::NotetypeId(0);
        ci.name = "Typing ignoring case".into();
        ci.templates[0].config.q_format = "{{Front}}

{{type:ci:Back}}".into();
        col.add_notetype(&mut ci, false).unwrap();
        let deck = col.get_or_create_normal_deck("Typing ci").unwrap();
        let mut note = ci.new_note();
        note.set_field(0, "to eat").unwrap();
        note.set_field(1, "comer").unwrap();
        col.add_note(&mut note, deck.id).unwrap();
        // Maths, as MathJax delimiters in a field.
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        let deck = col.get_or_create_normal_deck("Maths").unwrap();
        let mut note = basic.new_note();
        note.set_field(0, r"Roots of \(ax^2+bx+c\)?").unwrap();
        note.set_field(1, r"\[x = \frac{-b \pm \sqrt{b^2-4ac}}{2a}\]").unwrap();
        col.add_note(&mut note, deck.id).unwrap();
        // Image Occlusion: two masks, the other one hidden too ("oi=1").
        let image = typing.join("picture.png");
        std::fs::write(&image, b"not decoded by the backend").unwrap();
        let deck = col.get_or_create_normal_deck("Occlusion").unwrap();
        col.set_current_deck(deck.id).unwrap();
        col.add_image_occlusion_note(anki_proto::image_occlusion::AddImageOcclusionNoteRequest {
            image_path: image.to_string_lossy().into(),
            occlusions: "{{c1::image-occlusion:rect:left=.1:top=.2:width=.3:height=.4:oi=1}}\
                         {{c2::image-occlusion:ellipse:left=.5:top=.5:rx=.1:ry=.2:oi=1}}"
                .into(),
            header: String::new(),
            back_extra: String::new(),
            tags: vec![],
            notetype_id: 0,
        })
        .unwrap();
        col.close(None).unwrap();
    }
    ok("init", json!({ "base_dir": typing, "langs": ["en"] }));
    ok("open", json!({}));
    let decks = ok("deck_tree", json!({}));
    ok("select_deck", json!({ "deck_id": deck_id(&decks, "Typing") }));
    let card = ok("next_card", json!({}));
    assert_eq!(card["type_answer"], true);
    // The note types and card types (Settings › Study › Hiragana keyboard),
    // and which this card is.
    let types = ok("card_types", json!({}))["notetypes"].clone();
    let typing_type = types
        .as_array()
        .unwrap()
        .iter()
        .find(|nt| nt["name"] == "Basic (type in the answer)")
        .unwrap();
    assert_eq!(typing_type["templates"], json!([{ "ord": 0, "name": "Card 1", "typing": true }]));
    let basic = types.as_array().unwrap().iter().find(|nt| nt["name"] == "Basic").unwrap();
    assert_eq!(basic["templates"][0]["typing"], false);
    assert_eq!((card["notetype_id"].clone(), card["template_ord"].clone()), (typing_type["id"].clone(), json!(0)));
    let question = card["question"].as_str().unwrap();
    assert!(!question.contains("[[type:"), "{question}");
    assert!(question.contains(card["typed_marker"].as_str().unwrap()), "{question}");
    // (its preview: nothing to type, the answer it would be compared with)
    let preview = ok("preview_card", json!({ "card_id": card["card_id"] }));
    let front = preview["question"].as_str().unwrap();
    assert!(!front.contains(card["typed_marker"].as_str().unwrap()) && !front.contains("[[type:"), "{front}");
    assert!(preview["answer"].as_str().unwrap().contains("typeans"), "{preview}");
    assert!(question.contains(r#"href="anki-typeans:""#), "{question}");
    let answer = card["answer"].as_str().unwrap();
    assert!(!answer.contains("[[type:") && answer.contains("typeans"), "{answer}");
    let right = ok("type_answer", json!({ "typed": "hablar" }));
    assert!(right["answer"].as_str().unwrap().contains("typeGood"), "{right}");
    let wrong = ok("type_answer", json!({ "typed": "hablo" }));
    assert!(wrong["answer"].as_str().unwrap().contains("typeBad"), "{wrong}");
    ok("answer", json!({ "ease": 3 }));
    assert!(card["occlusions"].is_null());
    ok("select_deck", json!({ "deck_id": deck_id(&decks, "Typing ci") }));
    assert_eq!(ok("next_card", json!({}))["type_answer"], true);
    let right = ok("type_answer", json!({ "typed": "COMER" }));
    assert!(right["answer"].as_str().unwrap().contains("typeGood"), "{right}");
    ok("answer", json!({ "ease": 3 }));

    // Maths: rendered to cached SVGs, referenced by absolute path.
    ok("select_deck", json!({ "deck_id": deck_id(&decks, "Maths") }));
    let card = ok("next_card", json!({}));
    let question = card["question"].as_str().unwrap();
    assert!(question.contains("class=\"ankinx-math\"") && !question.contains("\\("), "{question}");
    let answer = card["answer"].as_str().unwrap();
    assert!(answer.contains("ankinx-math-display"), "{answer}");
    let svgs = std::fs::read_dir(typing.join("cache/math")).unwrap().count();
    assert!(svgs >= 2, "expected cached maths, found {svgs} files");
    ok("answer", json!({ "ease": 3 }));

    // Image Occlusion: masks for the app to draw, image marked for the view.
    ok("select_deck", json!({ "deck_id": deck_id(&decks, "Occlusion") }));
    let card = ok("next_card", json!({}));
    let io = &card["occlusions"];
    let question: Vec<_> = io["question"].as_array().unwrap().iter().collect();
    assert_eq!(question.len(), 2, "{io}");
    let active: Vec<_> = question.iter().filter(|s| s["state"] == "active").collect();
    assert_eq!(active.len(), 1, "{io}");
    assert!(question.iter().all(|s| s["occlude_inactive"] == true));
    assert!(io["answer"].as_array().unwrap().iter().any(|s| s["state"] == "highlight"), "{io}");
    assert_eq!(io["can_toggle"], true);
    let html = card["question"].as_str().unwrap();
    assert!(html.contains("#ankinx-io\""), "{html}");
    assert!(!html.contains("<canvas"), "{html}");
    // The browser's preview: the answer side, with the same masks.
    let preview = ok("preview_card", json!({ "card_id": card["card_id"] }));
    assert_eq!(preview["occlusions"]["answer"], io["answer"], "{preview}");
    assert!(preview["answer"].as_str().unwrap().contains("#ankinx-io\""), "{preview}");
    ok("shutdown", json!({}));

    // Custom scheduling, set on a computer (deck options > Advanced): the
    // code comes with each card, and the card is answered with the states
    // the app's page hands back, custom data included.
    let custom = dir.path().join("custom");
    std::fs::create_dir_all(&custom).unwrap();
    let code = "states.hard.normal.learning.scheduledSecs = 123 * 60;";
    {
        let mut col = CollectionBuilder::new(custom.join("collection.anki2"))
            .set_media_paths(custom.join("collection.media"), custom.join("collection.mdb"))
            .build()
            .unwrap();
        let deck = col.get_or_create_normal_deck("Scheduled").unwrap();
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        let mut note = basic.new_note();
        note.set_field(0, "uno").unwrap();
        note.set_field(1, "one").unwrap();
        col.add_note(&mut note, deck.id).unwrap();
        col.set_config_string(StringKey::CardStateCustomizer, code, false).unwrap();
        col.close(None).unwrap();
    }
    ok("init", json!({ "base_dir": custom, "langs": ["en"] }));
    ok("open", json!({}));
    let scheduled = deck_id(&ok("deck_tree", json!({})), "Scheduled");
    assert_eq!(ok("deck_options", json!({ "deck_id": scheduled }))["custom_scheduling"], true);
    ok("select_deck", json!({ "deck_id": scheduled }));
    let card = ok("next_card", json!({}));
    assert_eq!(card["custom_scheduling"], code);
    let context = &card["scheduling"]["context"];
    assert_eq!(context["deckName"], "Scheduled");
    assert!(context["seed"].as_str().is_some_and(|s| s.parse::<u64>().is_ok()), "{context}");
    let cid = card["card_id"].clone();
    // Good, with custom data for it (as packCustomData leaves it).
    let mut states = card["scheduling"]["states"].clone();
    states["good"]["customData"] = json!(r#"{"n":1}"#);
    let set = ok("set_scheduling_states", json!({ "card_id": cid, "states": states }));
    assert_eq!(set["buttons"], card["buttons"], "unchanged intervals, same labels");
    ok("answer", json!({ "ease": 3 }));
    // Due again within the learn-ahead time: the same card, with that data.
    let card = ok("next_card", json!({}));
    assert_eq!(card["card_id"], cid);
    let mut states = card["scheduling"]["states"].clone();
    assert_eq!(states["current"]["customData"], r#"{"n":1}"#);
    assert_eq!(error_kind("set_scheduling_states", json!({ "card_id": 1, "states": states })), "no_card");
    let bogus = json!({ "card_id": cid, "states": { "hard": { "normal": { "learning": { "scheduledSecs": -5 } } } } });
    assert_eq!(error_kind("set_scheduling_states", bogus), "args");
    // Custom data over Anki's limit: answering with it fails, as in Anki.
    states["easy"]["customData"] = json!(format!(r#"{{"x":"{}"}}"#, "y".repeat(100)));
    ok("set_scheduling_states", json!({ "card_id": cid, "states": states }));
    assert_eq!(error_kind("answer", json!({ "ease": 4 })), "backend");
    // Answered without the code having run: the card keeps its custom data.
    ok("next_card", json!({}));
    ok("answer", json!({ "ease": 1 }));
    let card = ok("next_card", json!({}));
    assert_eq!(card["card_id"], cid);
    let mut states = card["scheduling"]["states"].clone();
    assert_eq!(states["current"]["customData"], r#"{"n":1}"#);
    // What the code does to Hard: a 123-minute step, its label, its due time.
    states["hard"]["normal"]["learning"]["scheduledSecs"] = json!(123 * 60);
    let set = ok("set_scheduling_states", json!({ "card_id": cid, "states": states }));
    let hard = set["buttons"][1].as_str().unwrap();
    // A step that ends past the day's rollover (4:00) is a day, as Anki labels
    // and schedules it: a run in the two hours before 4:00 sees that instead.
    let now = chrono::Local::now();
    let rollover = (now - chrono::Duration::hours(4)).date_naive().succ_opt().unwrap().and_hms_opt(4, 0, 0).unwrap();
    let crosses = (rollover - now.naive_local()).num_minutes() < 123 + 5;
    assert_ne!(hard, card["buttons"][1], "{set}");
    if crosses {
        assert_eq!(hard, "1d", "{set}");
    } else {
        assert!(hard.contains('h'), "{set}");
    }
    ok("answer", json!({ "ease": 2 }));
    let done = ok("next_card", json!({}));
    assert_eq!(done["done"], true);
    // Due in 123 minutes (plus Anki's learning fuzz, up to 5), shown from
    // when it comes within the learn-ahead limit (20 minutes); tomorrow past the rollover.
    if !crosses {
        let wait = done["congrats"]["secs_until_next_learn"].as_i64().unwrap();
        assert!(((123 - 20) * 60..=(123 + 5 - 20) * 60).contains(&wait), "{done}");
    }
    // Turned off from deck options: FSRS doesn't do it (as in Anki), and the
    // code can only be removed here (undoably), not written.
    ok("set_deck_options", json!({ "deck_id": scheduled, "fsrs": true }));
    assert_eq!(ok("deck_options", json!({ "deck_id": scheduled }))["custom_scheduling"], true);
    let on = json!({ "deck_id": scheduled, "custom_scheduling": true });
    assert_eq!(error_kind("set_deck_options", on), "args");
    ok("set_deck_options", json!({ "deck_id": scheduled, "custom_scheduling": false }));
    let options = ok("deck_options", json!({ "deck_id": scheduled }));
    assert_eq!((&options["custom_scheduling"], &options["fsrs"]), (&json!(false), &json!(true)));
    assert_eq!(ok("undo", json!({}))["undone"], true);
    assert_eq!(ok("deck_options", json!({ "deck_id": scheduled }))["custom_scheduling"], true);
    ok("set_deck_options", json!({ "deck_id": scheduled, "custom_scheduling": false }));
    ok("shutdown", json!({}));

    // Profiles: a collection each. The first one is the data folder itself;
    // the others have a folder in "profiles", named from their first name.
    let has_deck = |name: &str| {
        let decks = ok("deck_tree", json!({}));
        decks["decks"].as_array().unwrap().iter().any(|d| d["name"] == name)
    };
    ok("init", json!({ "base_dir": custom, "langs": ["en"] }));
    let status = ok("open", json!({}));
    assert_eq!((&status["profile"], &status["profile_count"]), (&json!(""), &json!(1)));
    let work = ok("add_profile", json!({ "name": "  Work  &  日本語 " }))["id"].clone();
    assert_eq!(work, "Work");
    assert_eq!(error_kind("add_profile", json!({ "name": "work & 日本語" })), "exists");
    assert_eq!(error_kind("add_profile", json!({ "name": "  " })), "args");
    assert_eq!(ok("add_profile", json!({ "name": "日本語" }))["id"], "profile");
    assert_eq!(ok("add_profile", json!({ "name": "work" }))["id"], "work-2");
    // (a folder made on a computer is a profile too)
    std::fs::create_dir_all(custom.join("profiles").join("Copied")).unwrap();
    let list = ok("profiles", json!({}));
    let names: Vec<&str> = list["profiles"].as_array().unwrap().iter().map(|p| p["name"].as_str().unwrap()).collect();
    assert_eq!(names, ["", "Copied", "work", "Work & 日本語", "日本語"]);
    assert_eq!(list["profiles"][0]["current"], true);
    ok("rename_profile", json!({ "id": "", "name": "Home" }));
    assert_eq!(error_kind("rename_profile", json!({ "id": "Copied", "name": "home" })), "exists");
    ok("rename_profile", json!({ "id": "Copied", "name": "Copied" }));
    assert_eq!(error_kind("switch_profile", json!({ "id": "../custom" })), "no_profile");

    let status = ok("switch_profile", json!({ "id": work }));
    assert_eq!(status["profile"], "Work");
    assert_eq!(status["profile_name"], "Work & 日本語");
    assert_eq!((&status["open"], &status["profile_count"]), (&json!(true), &json!(5)));
    assert!(!has_deck("Scheduled"), "a collection of its own");
    assert!(custom.join("profiles").join("Work").join("collection.anki2").exists());
    assert!(status["media_dir"].as_str().unwrap().contains("Work"), "{status}");
    assert_eq!(error_kind("delete_profile", json!({ "id": work })), "in_use");
    assert_eq!(error_kind("delete_profile", json!({ "id": "" })), "args");
    // The profile in use is remembered.
    ok("shutdown", json!({}));
    let status = ok("init", json!({ "base_dir": custom, "langs": ["en"] }));
    assert_eq!(status["profile"], "Work");
    ok("open", json!({}));
    // A profile that can't be opened: the one in use stays, open.
    std::fs::write(custom.join("profiles").join("Copied").join("collection.anki2"), "not a database").unwrap();
    call("switch_profile", json!({ "id": "Copied" }))["kind"].as_str().expect("opening it fails");
    let status = ok("status", json!({}));
    assert_eq!((&status["profile"], &status["open"]), (&json!("Work"), &json!(true)));

    let status = ok("switch_profile", json!({ "id": "" }));
    assert_eq!(status["profile_name"], "Home");
    assert!(has_deck("Scheduled"));
    ok("delete_profile", json!({ "id": work }));
    assert!(!custom.join("profiles").join("Work").exists());
    assert_eq!(ok("profiles", json!({}))["profiles"].as_array().unwrap().len(), 4);
    assert_eq!(ok("status", json!({}))["profile_count"], 4);
    ok("shutdown", json!({}));
}
