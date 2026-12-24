//! Cards of shared decks for a comparison with Anki's own reviewer page: a
//! few of each template go to one deck, in order, for the desktop preview to
//! study; the same cards as Anki gives them to its page go to `cards.json`.
//! Usage: compare_cards <new data dir> <per template> <name=deck.apkg or page.html>...
//! (a page becomes a card: its CSS, then `=== front`, `=== back`)

use std::collections::BTreeMap;
use std::path::PathBuf;

use anki::collection::CollectionBuilder;
use anki::deckconfig::{NewCardGatherPriority, NewCardSortOrder};
use anki::prelude::*;
use anki::scheduler::new::NewCardDueOrder;
use anki::search::SortMode;
use anki_proto::deck_config::UpdateDeckConfigsMode;
use anki_proto::import_export::ImportAnkiPackageOptions;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let dir = PathBuf::from(&args[0]);
    let each: usize = args[1].parse().unwrap();
    std::fs::create_dir_all(dir.join("collection.media")).unwrap();
    // (any call: it sets up SQLite to read packages saved in WAL mode)
    unsafe {
        let response = anki_switch_core::ankinx_call(c"version".as_ptr(), std::ptr::null());
        anki_switch_core::ankinx_free(response);
    }
    let mut col = CollectionBuilder::new(dir.join("collection.anki2"))
        .set_media_paths(dir.join("collection.media"), dir.join("collection.mdb"))
        .build()
        .unwrap();
    let compare = col.get_or_create_normal_deck("Compare").unwrap().id;
    let mut picked: Vec<(String, CardId)> = Vec::new();
    for arg in &args[2..] {
        let (name, path) = arg.split_once('=').unwrap();
        let before = col.search_cards("", SortMode::NoOrder).unwrap();
        if path.ends_with(".html") {
            picked.push((name.into(), page_card(&mut col, name, &std::fs::read_to_string(path).unwrap())));
            continue;
        }
        if let Err(e) = col.import_apkg(path, ImportAnkiPackageOptions::default()) {
            println!("{name}: not imported: {e:?}");
            continue;
        }
        // (note type, template): its cards, in order
        let mut templates: BTreeMap<(i64, u16), Vec<CardId>> = BTreeMap::new();
        let before: std::collections::HashSet<CardId> = before.into_iter().collect();
        let mut all = col.search_cards("", SortMode::NoOrder).unwrap();
        all.retain(|c| !before.contains(c));
        all.sort();
        for cid in all {
            let card = col.storage.get_card(cid).unwrap().unwrap();
            let note = col.storage.get_note(card.note_id()).unwrap().unwrap();
            templates.entry((note.notetype_id.0, card.template_idx())).or_default().push(cid);
        }
        println!("{name}: {} templates", templates.len());
        for cards in templates.values() {
            // the first, the last and some between
            let n = each.min(cards.len());
            for i in 0..n {
                picked.push((name.into(), cards[if n == 1 { 0 } else { i * (cards.len() - 1) / (n - 1) }]));
            }
        }
    }
    let ids: Vec<CardId> = picked.iter().map(|(_, c)| *c).collect();
    col.set_deck(&ids, compare).unwrap();
    for (i, id) in ids.iter().enumerate() {
        col.sort_cards(&[*id], i as u32 + 1, 1, NewCardDueOrder::Preserve, false).unwrap();
    }
    let others: Vec<DeckId> =
        col.get_all_normal_deck_names(false).unwrap().into_iter().map(|(id, _)| id).filter(|id| *id != compare && id.0 != 1).collect();
    col.remove_decks_and_child_decks(&others).unwrap();
    // All in one go, each once.
    let info = col.get_deck_configs_for_update(compare).unwrap();
    let mut config = col.get_deck_config(DeckConfigId(1), true).unwrap().unwrap();
    config.inner.new_per_day = 9999;
    config.inner.learn_steps = vec![];
    config.inner.disable_autoplay = true;
    // (in the order of cards.json, a note's cards too)
    config.inner.set_new_card_gather_priority(NewCardGatherPriority::LowestPosition);
    config.inner.set_new_card_sort_order(NewCardSortOrder::NoSort);
    col.update_deck_configs(anki_switch_core::presets::update_request(&info, compare, vec![config], UpdateDeckConfigsMode::Normal))
        .unwrap();
    let mut out = Vec::new();
    for (name, id) in &picked {
        let card = col.storage.get_card(*id).unwrap().unwrap();
        let note = col.storage.get_note(card.note_id()).unwrap().unwrap();
        let notetype = col.get_notetype(note.notetype_id).unwrap().unwrap();
        let shown = col.render_existing_card(*id, false, false).unwrap();
        out.push(serde_json::json!({
            "deck": name, "type": notetype.name, "ord": card.template_idx(), "css": shown.css,
            "question": shown.question(), "answer": shown.answer(),
        }));
    }
    std::fs::write(dir.join("cards.json"), serde_json::to_string(&out).unwrap()).unwrap();
    println!("{} cards", out.len());
}

/// A card with a page's CSS and sides.
fn page_card(col: &mut Collection, name: &str, page: &str) -> CardId {
    let (css, rest) = page.split_once("=== front\n").unwrap();
    let (front, back) = rest.split_once("=== back\n").unwrap_or((rest, "{{FrontSide}}<hr id=answer>{{Back}}"));
    let mut notetype = (*col.get_notetype_by_name("Basic").unwrap().unwrap()).clone();
    notetype.id = NotetypeId(0);
    notetype.name = format!("Page {name}");
    notetype.config.css = css.into();
    notetype.templates[0].config.q_format = format!("{front}<i style=\"display:none\">{{{{Front}}}}</i>");
    notetype.templates[0].config.a_format = back.into();
    col.add_notetype(&mut notetype, false).unwrap();
    let mut note = notetype.new_note();
    note.set_field(0, name).unwrap();
    col.add_note(&mut note, DeckId(1)).unwrap();
    col.search_cards(note.id, SortMode::NoOrder).unwrap()[0]
}
