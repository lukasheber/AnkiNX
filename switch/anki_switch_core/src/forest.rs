//! The forest Memory Forest grows from a collection (app/forest): one tree a
//! day of new cards, grown by how well they are remembered, with its ponds,
//! animals and anniversaries, what the way you study brings to it (Nature:
//! fire, the asteroid, crows, tall grass, tumbleweeds, flowers, songbirds),
//! and the scene it is drawn in. A port of the add-on's study_log.py,
//! forest_data.py, memory.py, milestones.py, events.py, events_state.py and
//! scene.py's mood, at the commit pinned in app/library/PINS; names follow
//! theirs. Days are counted as `ago` (0 today, 1 yesterday, ...), as there.
//!
//! The add-on's defaults throughout: every deck, suspended cards keep their
//! trees, no start date. What it remembers between days (the animals that
//! came and when, the ancient trees, what was shown) is the caller's
//! `memory`, kept as its state file is.

use std::collections::BTreeMap;
use std::collections::HashMap;
use std::collections::HashSet;

use anki::collection::Collection;
use anki::error::Result;
use chrono::DateTime;
use chrono::Datelike;
use chrono::NaiveDate;
use chrono::TimeZone;
use chrono::Utc;
use regex::Regex;
use serde_json::json;
use serde_json::Map;
use serde_json::Value;
use sha1::Digest;
use sha1::Sha1;

const DAY_SECS: i64 = 86400;
// Revlog types 0-3 are real study (learn, review, relearn, filtered); 4+ are
// manual reschedules and resets.
// any answer that counts as a review: on the heatmap, in the review counts and the streak
const ANSWERED: &str = "ease > 0 and type in (0, 1, 2, 3)";
// An answer in a filtered deck that doesn't reschedule (a preview): real work, but it plants and
// dates no tree, and says nothing about when a card is due. The v3 scheduler logs it as type 3 with
// factor 0, and its delay as a negative lastIvl (study_log.PREVIEW). (load_free_days checks the
// same in Rust; the SQL form is for its reference in the tests.)
#[cfg_attr(not(test), allow(dead_code))]
const PREVIEW: &str = "(type = 3 and (lastIvl < 0 or factor = 0))";
// an answer that can plant or date a tree (study_log.TREE_ANSWER, and on the review log as r)
const TREE_ANSWER: &str = "ease > 0 and type in (0, 1, 2, 3) and not (type = 3 and (lastIvl < 0 or factor = 0))";
const TREE_ANSWER_R: &str =
    "r.ease > 0 and r.type in (0, 1, 2, 3) and not (r.type = 3 and (r.lastIvl < 0 or r.factor = 0))";
// where a borrowed card stands in its home deck, on the cards as c, and which cards are due at all:
// a new card has no due day, though a filter that doesn't reschedule puts it in queue 2
const HOME_DUE: &str = "case when c.odid != 0 and c.odue != 0 then c.odue else c.due end";
const HAS_DUE_DAY: &str = "c.type != 0 and c.queue in (2, 3, 4)";
// (a due this big is a timestamp: a learning step, due by the clock, so today)
const TIMESTAMP: i64 = 1_000_000_000;
const LAPSE_WINDOW_DAYS: i64 = 7;
// Only cards studied within this many days count as a leech.
const ACTIVE_DAYS: i64 = 60;
// A leech whose interval has grown this far is cured.
const CURED_IVL: i64 = 21;

const MATURE_DAYS: f64 = 21.0;
const OLD_DAYS: f64 = 180.0;
const ANCIENT_DAYS: f64 = 365.0;
const SEEDLING: i64 = 0;
const SAPLING: i64 = 1;
const YOUNG: i64 = 2;
const MATURE: i64 = 3;
const OLD: i64 = 4;
const ANCIENT: i64 = 5;
const SAPLING_LEARNING_SHARE: f64 = 0.5;
const CROWN_SIZE_CARDS: (i64, i64) = (15, 40);
const PINE_PERCENT: u32 = 34;
const HEALTH_THRESHOLDS: [f64; 3] = [0.12, 0.25, 0.45];
const HEALTH_MIN_STAGE: i64 = MATURE;
const BREAK_DAYS: i64 = 7;
// ... and a break makes a pond only while the forest has this many trees for each of its ponds
const TREES_PER_POND: i64 = 20;
const MAX_INDIVIDUAL_TREES: usize = 730;
// how long from its first tree a forest's new trees glow on their day (payload.NEW_TREE_GLOW_DAYS)
const NEW_TREE_GLOW_DAYS: i64 = 7;

// FSRS forgetting curve (memory.py)
const DEFAULT_DECAY: f64 = 0.5;
const STABILITY_RECALL: f64 = 0.9;

// events.py: big learning days, cured leeches' songbirds, Nature's strikes
// and fire, tall grass, review hell
const BIG_DAY_WINDOW: i64 = 14;
const BIG_DAY_JUMP: f64 = 1.25;
const BIG_DAY_MORE: i64 = 2;
const BIG_DAY_HISTORY: usize = 7;
const CURED_DAYS: i64 = 7;
const LOOKBACK_DAYS: i64 = 3660;
const STRIKE_NEWS_DAYS: i64 = 7;
const CRATER_GONE_DAYS: i64 = 400;
const FIRE_FROM: i64 = 3;
const FIRE_PER_DAY: f64 = 0.05;
const FIRE_MAX: f64 = 0.5;
const FIRE_HEAL_DAYS: i64 = 7;
const STAGNANT_AFTER: i64 = 7;
const STAGNANT_FULL: i64 = 30;
const STAGNANT_REVIEWING: i64 = 3;
const REVIEW_HELL_TIMES: i64 = 2;
const REVIEW_HELL_MIN: i64 = 30;
const REVIEW_HELL_USUAL_DAYS: i64 = 30;
const BACKLOG_CLEARED_WITHIN: i64 = 7;

// milestones.py
const RABBIT_TREES: i64 = 50;
const DEER_STREAK: i64 = 30;
const STAG_STREAK: i64 = 100;
const FOX_REVIEWS: i64 = 10_000;
const CABIN_AGE_DAYS: i64 = 365;
const BEAR_STREAK: i64 = 730;
const SQUIRREL_MATURE: i64 = 10_000;
const EAGLE_MATURE: i64 = 25_000;

// scene.py
const WIND_CHANCE: f64 = 0.3;
// Without the place's own, the sun rises and sets at these local times; dawn and
// dusk last this long either side, golden hour as long before dusk.
const DEFAULT_SUNRISE: (u32, u32) = (6, 30);
const DEFAULT_SUNSET: (u32, u32) = (19, 0);
const TWILIGHT_MINUTES: i64 = 60;
const METEOR_SHOWER_STREAKS: [i64; 6] = [100, 200, 365, 500, 730, 1000];
const PERSEIDS: (u32, u32) = (8, 12);
const DAYS_PER_YEAR: i64 = 365;
const SYNODIC_MONTH: f64 = 29.530588853;
// 2000-01-06 18:14 UTC, a new moon
const KNOWN_NEW_MOON: i64 = 947_182_440;

/// When the forest is worked out: the collection's day and the clock.
#[derive(Clone, Copy)]
pub struct Moment {
    /// When Anki's day ends (the scheduler's day_cutoff).
    pub cutoff: i64,
    /// Anki's day number (sched.today).
    pub today: i64,
    /// Now, in seconds.
    pub now: f64,
}

/// The scenery the forest is drawn in, as a preset has it.
pub struct Look {
    pub environment: String,
    pub landscape: String,
    pub landmark: String,
    pub weather: String,
    pub time: String,
    /// The real sky: the weather is the live weather (`live`, the preset's own
    /// without it) and the time of day follows the clock.
    pub real_sky: bool,
    /// The live weather now (weather::current), and the place it is for.
    pub live: Option<Value>,
    pub city: Option<String>,
    /// The scenery's preset (its key; Surprise me daily's pick of the day): kept for each day
    /// studied, for next year's recap (year_log.py). None: nothing kept.
    pub scenery: Option<String>,
}

/// What the forest is grown with, besides the collection.
pub struct Options {
    /// "peaceful", "wild" or "merciless" (events.py's Nature).
    pub nature: String,
    /// What Customize changed in it (the config's `nature_custom`: Rules::of).
    pub nature_custom: Value,
    /// The review log is all there: this session's sync has finished, or the
    /// collection doesn't sync. Until then a day studied on another device
    /// looks missed, so no strike, fire, smoke or doom that hasn't shown yet
    /// comes (events_state.settled).
    pub settled: bool,
    /// The heatmap's weeks start on this day (Sunday 0, Monday 1).
    pub week_start: i64,
    /// What counts (the add-on's Decks tab): decks left out, with their
    /// subdecks (`excluded_decks`); the day the forest starts (`ignore_before`,
    /// ISO) and whether the trees from before it stay (`keep_earlier_trees`);
    /// whether suspended cards keep their trees (`keep_suspended`, the default).
    pub excluded: Vec<i64>,
    pub ignore_before: Option<String>,
    pub keep_earlier_trees: bool,
    pub keep_suspended: bool,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            nature: "peaceful".into(),
            nature_custom: Value::Null,
            settled: true,
            week_start: 1,
            excluded: vec![],
            ignore_before: None,
            keep_earlier_trees: false,
            keep_suspended: true,
        }
    }
}

/// What the forest counts, as SQL and days (scope.py): every deck but those left out, from
/// the start date if there is one.
struct Scope {
    /// Conditions to add to a query on cards (as c) and on the review log (study_log._filters).
    in_decks: String,
    only: String,
    /// Whether any deck is left out.
    excluding: bool,
    /// The decks left out, with their subdecks.
    excluded: Vec<i64>,
    /// When the forest's trees begin, in ms (trees_since): 0 for no start, or with the trees
    /// from before it kept.
    since_ms: i64,
    /// The start date (since), as days ago and as written, whether or not its trees are kept.
    start_ago: Option<i64>,
    start: Option<String>,
    /// The start date as days ago while the trees from before it are kept (counts_since): the
    /// day the ponds, Nature and the animals count from.
    counted: Option<i64>,
    /// Suspended cards keep their trees.
    suspended: bool,
}

/// Every deck left out of the forest, the ones chosen and all their subdecks
/// (scope.excluded_decks), as Anki names them in the decks table.
fn excluded_decks(col: &Collection, chosen: &[i64]) -> Result<Vec<i64>> {
    if chosen.is_empty() {
        return Ok(vec![]);
    }
    let mut decks: Vec<(i64, String)> = Vec::new();
    {
        let mut st = col.storage.db().prepare("select id, name from decks")?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            decks.push((r.get(0)?, r.get(1)?));
        }
    }
    let mut out = Vec::new();
    for &id in chosen {
        let Some((_, name)) = decks.iter().find(|(d, _)| *d == id) else { continue }; // (deleted since)
        let under = format!("{name}\x1f");
        out.extend(decks.iter().filter(|(_, n)| n == name || n.starts_with(&under)).map(|(d, _)| *d));
    }
    out.sort();
    out.dedup();
    Ok(out)
}

fn scope_of(col: &Collection, at: Moment, opts: &Options) -> Result<Scope> {
    let out = excluded_decks(col, &opts.excluded)?;
    let ids = out.iter().map(|d| d.to_string()).collect::<Vec<_>>().join(",");
    // (a card borrowed by a filtered deck has its home deck in odid, which Anki's own deck: search follows)
    let (in_decks, only) = if out.is_empty() {
        (String::new(), String::new())
    } else {
        (
            format!(" and coalesce(nullif(c.odid, 0), c.did) not in ({ids})"),
            format!(" and cid not in (select id from cards c where coalesce(nullif(c.odid, 0), c.did) in ({ids}))"),
        )
    };
    // the start date's first moment: never after Anki's today (scope.since, study_log.day_start)
    let start = opts.ignore_before.as_deref().and_then(|d| NaiveDate::parse_from_str(d, "%Y-%m-%d").ok());
    let start_ago = start.map(|date| (day_date(0, at.cutoff) - date).num_days().max(0));
    let since_secs = start_ago.map(|days| at.cutoff - (days + 1) * DAY_SECS);
    Ok(Scope {
        in_decks,
        only,
        excluding: !out.is_empty(),
        excluded: out.clone(),
        since_ms: if opts.keep_earlier_trees { 0 } else { since_secs.map_or(0, |s| s * 1000) },
        start_ago,
        start: start.and(opts.ignore_before.clone()),
        counted: if opts.keep_earlier_trees { start_ago } else { None },
        suspended: opts.keep_suspended,
    })
}

/// The page's data (web/core.js AF.mount's `data`) for the whole collection,
/// as payload.payload makes it. `memory` is what the add-on keeps in its
/// state file (the animals that came, the ancient trees, what was shown):
/// read and updated here, saved by the caller.
pub fn page(col: &mut Collection, at: Moment, look: &Look, opts: &Options, memory: &mut Value) -> Result<Value> {
    if !memory.as_object().is_some_and(|m| !m.is_empty()) {
        // a new install: the day is kept, for the first day's welcome (news.settling_in; an
        // install from before this was kept never has one)
        *memory = json!({ "installed": iso(day_date(0, at.cutoff)) });
    }
    let scope = scope_of(col, at, opts)?;
    let rows = load_rows(col, at.cutoff, &scope)?;
    let forest = build_forest(&rows, at, scope.counted);
    let level = nature_level(&opts.nature);
    let rules = Rules::of(level, &opts.nature_custom);
    // a forest's first week, as it grew (not begun again by an asteroid): its new trees glow
    let first_week = forest.trees.first().is_some_and(|t| ago(t) < NEW_TREE_GLOW_DAYS);
    let days = &rows.review_days;
    let date = |d: i64| iso(day_date(d, at.cutoff));
    let mut trees = forest.trees;
    // (every tree the study planted, before an asteroid takes any: the year's recap counts them)
    let planted = trees.clone();
    let mut stats = forest.stats;
    // Nature goes by every deck you study, whichever the forest leaves out, from the start
    // date (events_state._nature_days): with neither, the forest's own days
    let nature_days: HashSet<i64> = if !scope.excluding && scope.start_ago.is_none() {
        days.clone()
    } else {
        let (all, _) = day_counts(col, at.cutoff, "", 0)?;
        all.into_keys().filter(|&d| scope.start_ago.is_none_or(|s| d <= s)).collect()
    };

    // Nature (events_state.apply)
    let mut extras = Map::new();
    extras.insert("nature".into(), json!(level));
    extras.insert("craters".into(), json!([]));
    extras.insert("strike".into(), Value::Null);
    extras.insert("doom".into(), Value::Null);
    extras.insert("fire".into(), Value::Null);
    extras.insert("strikeAfter".into(), json!(rules.strike_after));
    let mut struck = None;
    let strike_since = strike_rule_since(memory, level, rules.strike_after, &date(0));
    if level == "merciless" {
        let after = rules.strike_after;
        let held = held(&nature_days, after, opts.settled, memory, &date);
        let out = merciless(&trees, &nature_days, &held, after);
        if let (Some(&last), true) = (out.hits.last(), opts.settled) {
            remember_shown(memory, "strike", &date(last));
        }
        if let Some(latest) = &out.latest {
            let craters: Vec<Value> = out
                .craters
                .iter()
                .map(|c| json!({ "ago": c.ago, "lost": c.lost, "streak": c.streak, "date": date(c.ago) }))
                .collect();
            extras.insert("craters".into(), json!(craters));
            // it plays by itself once, while it is news and hasn't been seen (`fresh`: with the
            // forest it took); the journal tells it until it has, and for the rest of that day
            // (events_state.strike_payload). A strike from before the day the strike rule last
            // changed is no news: it is there only because the setting changed
            let news = latest.ago <= STRIKE_NEWS_DAYS && strike_since.as_ref().is_none_or(|s| date(latest.ago) >= *s);
            let seen_key = date(latest.ago);
            let fresh = news && !strike_seen(memory, &seen_key);
            let told = news && (fresh || memory["strike_seen_day"].as_i64() == Some(at.today));
            let mut strike = json!({ "date": date(latest.ago), "lost": latest.lost, "seen": seen_key,
                                     "fresh": fresh, "news": news, "told": told });
            if fresh {
                let (before, merged) = merge_old(latest.before.clone());
                strike["before"] = json!(before);
                strike["merged"] = merged;
            }
            extras.insert("strike".into(), strike);
        }
        if let Some(&hit) = out.hits.last() {
            // the forest now: only what grew since, its streak, reviews and animals counted from there
            struck = Some(at.today - hit);
            let reviews = rows.day_reviews.iter().filter(|(d, _)| **d < hit).map(|(_, n)| n).sum();
            let since: HashSet<i64> = days.iter().filter(|d| **d < hit).copied().collect();
            let (streak, longest) = streaks(&since, &HashSet::new());
            trees = out.trees;
            stats = make_stats(&trees, streak, longest, reviews, rows.today_reviews);
        }
        if let Some(doom) = out.doom.filter(|_| shows(memory, "doom", &date(0), opts.settled)) {
            extras.insert("doom".into(), doom);
        }
    } else if level == "wild" {
        let (burning, fire) = set_fire(&trees, &nature_days, Some(MAX_INDIVIDUAL_TREES), rules.fire_from, rules.fire_heal);
        let kind = fire.as_ref().and_then(|f| {
            if f["smoke"].as_i64().unwrap_or(0) > 0 {
                Some("smoke")
            } else if f["trees"].as_i64().unwrap_or(0) > 0 {
                Some("fire")
            } else {
                None
            }
        });
        let shown = match (kind, &fire) {
            (Some(kind), Some(f)) => shows(memory, kind, &date(f["began"].as_i64().unwrap_or(0)), opts.settled),
            _ => true,
        };
        if shown {
            trees = burning;
            extras.insert("fire".into(), fire.unwrap_or(Value::Null));
        }
    }
    // (the first tree standing: after an asteroid, the new forest's)
    let seed = trees.first().map_or(0, |t| t["seed"].as_i64().unwrap_or(0));
    // the animals: each forest there has been earns its own (one begun at a start date, or by an
    // asteroid); one that keeps the trees from before its start date earns them from all that
    // stands, remembered apart from those earned from the start date alone
    let mut key = struck.map_or_else(|| "all".to_string(), |s| s.to_string());
    if let Some(start) = &scope.start {
        let kept = if scope.counted.is_some() { " kept" } else { "" };
        key = format!("from {start}{kept} {key}");
    }
    let visitors = animals(memory, &key, &stats, at.today);
    let mut trees = mark_big_days(&trees);
    let mut stagnation = stagnation(&trees, days, rules.grass_after);
    if stagnation > 0.0 && !has_new_cards(col, &scope.in_decks)? {
        stagnation = 0.0; // every card learned: reviewing alone is what is left to do
    }
    let mut backlog = backlog(col, memory, at, &scope)?;
    let cured = load_cured(col, at.cutoff, CURED_DAYS, &scope.in_decks)?;
    for t in trees.iter_mut() {
        if let Some(n) = cured.get(&ago(t)) {
            t.insert("cured".into(), json!(n));
        }
    }
    // the bad habits' marks that are off taken out: all three on Peaceful, and any Customize
    // turned off; the page is told which are on (events_state.keep_calm)
    extras.insert("marks".into(), json!({ "crows": rules.crows, "grass": rules.grass, "tumbleweeds": rules.tumbleweeds }));
    if !rules.crows {
        for t in trees.iter_mut() {
            t.remove("leeches");
        }
    }
    if !rules.grass {
        stagnation = 0.0;
    }
    if !rules.tumbleweeds {
        // none roll, and none blow away the day it is cleared: the journal says so plainly
        if backlog["cleared"] == true {
            extras.insert("cleared_quietly".into(), json!(true));
        }
        backlog.insert("hell".into(), json!(0.0));
        backlog.insert("cleared".into(), json!(false));
    }
    let today = day_date(0, at.cutoff);
    let new_ancient = new_ancient_today(memory, &trees, today, scope.start.as_deref());

    let anniversaries_all = anniversaries(&trees, today);
    let mut events = scene_events(&stats, today);
    if new_ancient {
        events.push("new_ancient");
    }
    // the journal: today's news, else the forest's own line - which, for the night sky's
    // events, depends on the sky the page draws (a clear night or not): one for each
    // (and on a new install's first day, on years of history: where all these trees came from)
    let welcome = (trees.len() > 1 && memory["installed"].as_str() == Some(iso(today).as_str()))
        .then(|| line("journal.grown_from_your_reviews_since", None,
                      json!({ "date": trees[0]["date"], "dates": ["date"], "style": "long" })));
    let journal_lines = match news_line(&extras, &backlog) {
        Some(news) => json!({ "starry": news, "plain": news }),
        None => json!({
            "starry": journal(&stats, &visitors, &events, &trees, &anniversaries_all, stagnation, today, true)
                .or_else(|| welcome.clone()),
            "plain": journal(&stats, &visitors, &events, &trees, &anniversaries_all, stagnation, today, false)
                .or(welcome),
        }),
    };
    // the study heatmap's (payload._calendar, for the whole collection, as the deck list has it)
    let free = load_free_days(col, at.cutoff, &scope.only)?;
    let calendar = calendar(col, at, &rows, &trees, &visitors, &free, opts.week_start, &scope)?;
    // the year's look back, from Dec 1 to Jan 15: its days the heatmap's (with a start date, the
    // whole record it shows), its animals the forest's own (payload._recap)
    let look_back = if recap_year_for(today).is_some() {
        let record = if scope.counted.is_none() && scope.start_ago.is_some() {
            Some(day_counts(col, at.cutoff, &scope.only, 0)?)
        } else {
            None
        };
        let (shown, times) = record.as_ref().map_or((&rows.day_reviews, &rows.day_time), |(r, t)| (r, t));
        // (never in the forest's way)
        recap(col, at, memory, shown, times, &rows.day_reviews, &trees, &planted, &visitors, &free, opts.week_start, &scope)
            .unwrap_or(None)
    } else {
        None
    };
    let mood = mood(look, at.now);
    // today's scenery and real weather kept for next year's recap, on a day you studied (payload._log_day)
    if let (Some(scenery), true) = (&look.scenery, rows.today_reviews > 0) {
        let _ = record_day(col, today, scenery, &mood);
    }
    let all = trees.len();
    let (kept, merged) = merge_old(trees);
    let merged_count = all - kept.len();
    let mut anniversaries: Vec<usize> = anniversaries_all
        .iter()
        .filter(|&&i| i >= merged_count)
        .map(|&i| i - merged_count)
        .collect();
    // (in a forest's first week the day's new tree is a sprout that's easy to miss: the same glow
    // finds it)
    if first_week && kept.last().is_some_and(|t| ago(t) == 0) {
        anniversaries = vec![all - 1];
    }
    // the page's streak: every day you studied in the decks it counts, passing over days with
    // nothing due - your real one, which a start date leaves whole (payload._page_stats)
    let streak_days: HashSet<i64> = if scope.since_ms == 0 {
        days.clone()
    } else {
        day_counts(col, at.cutoff, &scope.only, 0)?.0.into_keys().collect()
    };
    let (streak, longest) = streaks(&streak_days, &free);
    let mut page_stats = stats;
    page_stats.insert("streak".into(), json!(streak));
    page_stats.insert("longest_streak".into(), json!(longest));
    page_stats.insert("streak_week".into(), json!(7));
    let page_trees: Vec<Value> = kept
        .into_iter()
        .map(|mut t| {
            // (the page needs neither: payload.PAGE_LEAVES_OUT)
            t.remove("mature");
            t.remove("day");
            Value::Object(t)
        })
        .collect();
    let mut out = json!({
        "trees": page_trees,
        "stats": page_stats,
        "visitors": visitors,
        "anniversaries": anniversaries,
        "mood": mood,
        "events": events,
        "merged": merged,
        "forestSeed": seed,
        "dayNumber": today.num_days_from_ce(),
        "testForest": false,
        "animations": true,
        "tooltips": true,
        "stagnation": stagnation,
        "backlog": backlog,
        "journalLines": journal_lines,
        "calendar": calendar,
        "recap": look_back,
    });
    out.as_object_mut().unwrap().extend(extras);
    Ok(out)
}

/// What the forest is worked out from, in short: the same until the day, the
/// scenery, or the collection's reviews, cards or notes change.
/// (It reads three whole tables: see [modified] for the quick check first.)
pub fn key(col: &Collection, at: Moment, look: &Look) -> Result<String> {
    let db = col.storage.db();
    let (reviews, newest): (i64, Option<i64>) =
        db.query_row("select count(), max(id) from revlog", [], |r| Ok((r.get(0)?, r.get(1)?)))?;
    let (cards, cards_mod): (i64, Option<i64>) =
        db.query_row("select count(), max(mod) from cards", [], |r| Ok((r.get(0)?, r.get(1)?)))?;
    let notes_mod: Option<i64> = db.query_row("select max(mod) from notes", [], |r| r.get(0))?;
    Ok(format!(
        "{} {} {} {} {} {} | {reviews} {newest:?} {cards} {cards_mod:?} {notes_mod:?}",
        at.cutoff, look.environment, look.landscape, look.landmark, look.weather, look.time
    ))
}

/// The collection's modification time: rslib moves it with every change it saves (reviews,
/// edits, but also choosing a deck or folding one: changes the forest doesn't grow from; undo
/// puts back the time from before). The same time: the same collection, so the same forest,
/// without reading the tables [key] reads.
pub fn modified(col: &Collection) -> Result<i64> {
    Ok(col.storage.db().query_row("select mod from col", [], |r| r.get(0))?)
}

/// The moment the collection is at now.
pub fn now(col: &mut Collection) -> Result<Moment> {
    let timing = col.timing_today()?;
    Ok(Moment {
        cutoff: timing.next_day_at.0,
        today: timing.days_elapsed as i64,
        now: std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs_f64())
            .unwrap_or(0.0),
    })
}

// ---------- the collection (study_log.py) ----------

struct Rows {
    cards: Vec<(i64, i64, i64, i64, String)>, // (cid, type, queue, ivl, data)
    first_last: HashMap<i64, (i64, i64)>,     // cid -> (first review ms, last review ms)
    recent_lapses: HashSet<i64>,
    review_days: HashSet<i64>,
    day_reviews: HashMap<i64, i64>, // days ago -> reviews that day
    day_time: HashMap<i64, i64>,    // days ago -> seconds those reviews took
    total_reviews: i64,
    today_reviews: i64,
    leeches: HashSet<i64>,
}

/// Each day's reviews and the seconds they took, as days ago, in the decks `only` lets through
/// and from `since_ms` (0: all of them) (study_log.load_day_reviews and load_day_time).
fn day_counts(col: &Collection, cutoff: i64, only: &str, since_ms: i64) -> Result<(HashMap<i64, i64>, HashMap<i64, i64>)> {
    let since = if since_ms > 0 { format!(" and id >= {since_ms}") } else { String::new() };
    let (mut reviews, mut time) = (HashMap::new(), HashMap::new());
    let mut st = col.storage.db().prepare(&format!(
        "select (?1 - 1 - id / 1000) / {DAY_SECS}, count(), sum(time) from revlog \
         where {ANSWERED} and id < ?2{only}{since} group by 1"
    ))?;
    let mut rows = st.query([cutoff, cutoff * 1000])?;
    while let Some(r) = rows.next()? {
        let day: i64 = r.get(0)?;
        reviews.insert(day, r.get::<_, i64>(1)?);
        time.insert(day, r.get::<_, i64>(2)? / 1000);
    }
    Ok((reviews, time))
}

/// What the forest is grown from (study_log.load_rows): the cards it counts, each one's
/// first and last review, each day's reviews, the lapses of the last week and the leeches.
fn load_rows(col: &Collection, cutoff: i64, scope: &Scope) -> Result<Rows> {
    let db = col.storage.db();
    let (in_decks, only) = (&scope.in_decks, &scope.only);
    let mut cards = Vec::new();
    {
        let suspended = if scope.suspended { "" } else { " and c.queue != -1" };
        let mut st = db.prepare(&format!(
            "select c.id, c.type, c.queue, c.ivl, c.data from cards c where c.type != 0{suspended}{in_decks}"
        ))?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            cards.push((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get::<_, Option<String>>(4)?.unwrap_or_default()));
        }
    }
    // (each card's whole history dates it: not from the start date)
    let mut first_last: HashMap<i64, (i64, i64)> = HashMap::new();
    {
        let mut st = db.prepare(&format!(
            "select cid, min(id), max(id) from revlog not indexed where {TREE_ANSWER}{only} group by cid"
        ))?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            first_last.insert(r.get(0)?, (r.get(1)?, r.get(2)?));
        }
    }
    let (day_reviews, day_time) = day_counts(col, cutoff, only, scope.since_ms)?;
    if scope.since_ms > 0 {
        // nothing first studied before it: its tree would stand before the forest begins
        cards.retain(|c| first_last.get(&c.0).map_or(c.0, |fl| fl.0) >= scope.since_ms);
    }
    let after = if scope.since_ms > 0 { format!("{only} and id >= {}", scope.since_ms) } else { only.clone() };
    let lapse_since = (cutoff - LAPSE_WINDOW_DAYS * DAY_SECS) * 1000;
    let mut recent_lapses = HashSet::new();
    {
        let mut st = db.prepare(&format!("select distinct cid from revlog where type = 1 and ease = 1 and id > ?1{after}"))?;
        let mut rows = st.query([lapse_since])?;
        while let Some(r) = rows.next()? {
            recent_lapses.insert(r.get(0)?);
        }
    }
    let active_ms = (cutoff - ACTIVE_DAYS * DAY_SECS) * 1000;
    let mut leeches = HashSet::new();
    {
        let mut st = db.prepare(&format!(
            "select c.id from cards c join notes n on n.id = c.nid where lower(n.tags) like '% leech %' and c.ivl < {CURED_IVL}{in_decks}"
        ))?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            let cid: i64 = r.get(0)?;
            if first_last.get(&cid).is_some_and(|&(_, last)| last >= active_ms) {
                leeches.insert(cid);
            }
        }
    }
    Ok(Rows {
        cards,
        first_last,
        recent_lapses,
        total_reviews: day_reviews.values().sum(),
        today_reviews: day_reviews.get(&0).copied().unwrap_or(0),
        review_days: day_reviews.keys().copied().collect(),
        day_reviews,
        day_time,
        leeches,
    })
}

/// The leeches cured within the last `days` days and still cured, by their tree's day.
fn load_cured(col: &Collection, cutoff: i64, days: i64, in_decks: &str) -> Result<HashMap<i64, i64>> {
    let db = col.storage.db();
    let since_ms = (cutoff - days * DAY_SECS) * 1000;
    let mut st = db.prepare(&format!(
        "select c.id, (select min(r.id) from revlog r where r.cid = c.id and {TREE_ANSWER_R}) \
         from cards c join notes n on n.id = c.nid \
         where lower(n.tags) like '% leech %' and c.queue != -1 and c.ivl >= {CURED_IVL} \
         and exists (select 1 from revlog r where r.cid = c.id and r.ivl >= {CURED_IVL} \
         and r.lastIvl < {CURED_IVL} and r.id >= ?1){in_decks}"
    ))?;
    let mut out = HashMap::new();
    let mut rows = st.query([since_ms])?;
    while let Some(r) = rows.next()? {
        let Some(first) = r.get::<_, Option<i64>>(1)? else { continue };
        let d = days_ago(first as f64 / 1000.0, cutoff);
        if d >= 0 {
            *out.entry(d).or_insert(0) += 1;
        }
    }
    Ok(out)
}

/// The days with no review and nothing due, which a streak passes over
/// (study_log.load_free_days, for the whole collection).
///
/// Each review leaves its card due from its due day until the card's next review (or today, for
/// a card still in learning or review). One pass over the log, oldest first, keeping each card's
/// latest entry: the same spans as SQL's `lead() over (partition by cid order by id)`, which sorts
/// the whole log (half the forest's time on a big collection; load_free_days_sql in the tests).
fn load_free_days(col: &Collection, cutoff: i64, only: &str) -> Result<HashSet<i64>> {
    let db = col.storage.db();
    let day = |id: i64| (cutoff - 1 - id / 1000) / DAY_SECS;
    let mut active = HashSet::new();
    {
        let mut st = db.prepare("select id from cards where queue in (1, 2, 3)")?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            active.insert(r.get::<_, i64>(0)?);
        }
    }
    let mut studied = HashSet::new();
    let mut oldest: Option<i64> = None;
    // each card's latest entry so far: the day its card fell due (None: no interval)
    let mut latest: HashMap<i64, Option<i64>> = HashMap::new();
    // (due day, the day after the next review): -1 for none, 0 for still due today
    let mut spans: Vec<(i64, i64)> = Vec::new();
    {
        let mut st = db.prepare(&format!(
            "select id, cid, ivl, ease, type, lastIvl, factor from revlog where id < ?1{only} order by id"
        ))?;
        let mut rows = st.query([cutoff * 1000])?;
        while let Some(r) = rows.next()? {
            let (id, cid, ivl, ease, kind): (i64, i64, i64, i64, i64) = (r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get(4)?);
            let (last_ivl, factor): (i64, i64) = (r.get(5)?, r.get(6)?);
            let d = day(id);
            // (ANSWERED)
            if ease > 0 && (0..=3).contains(&kind) {
                studied.insert(d);
            }
            // (PREVIEW: neither a span nor the end of one)
            if kind == 3 && (last_ivl < 0 || factor == 0) {
                continue;
            }
            oldest = Some(oldest.map_or(d, |o| o.max(d)));
            let due_on = match ivl {
                i if i > 0 => Some(d - i),
                i if i < 0 => Some((cutoff - 1 - id / 1000 + i) / DAY_SECS),
                _ => None,
            };
            if let Some(Some(previous)) = latest.insert(cid, due_on) {
                spans.push((previous, d + 1));
            }
        }
    }
    for (cid, due_on) in latest {
        if let Some(due_on) = due_on {
            spans.push((due_on, if active.contains(&cid) { 0 } else { -1 }));
        }
    }
    let Some(oldest) = oldest else { return Ok(HashSet::new()) };
    let mut ranges: HashMap<(i64, i64), i64> = HashMap::new();
    for (due_on, newer) in spans {
        let older = due_on.min(oldest);
        if older >= newer.max(0) {
            *ranges.entry((older, newer)).or_insert(0) += 1;
        }
    }
    let mut due = vec![0i64; oldest as usize + 2];
    let mut after: Vec<i64> = studied.iter().copied().collect();
    after.sort();
    for ((older, newer), n) in ranges {
        let mut newer = newer;
        if newer < 0 {
            // due until the first day studied on or after its due day
            let at = after.partition_point(|&d| d <= older);
            newer = if at > 0 { after[at - 1] + 1 } else { 0 };
            if newer > older {
                continue;
            }
        }
        due[newer as usize] += n;
        due[older as usize + 1] -= n;
    }
    let mut free = HashSet::new();
    let mut level = 0;
    for d in 0..=oldest {
        level += due[d as usize];
        if !studied.contains(&d) && level <= 0 {
            free.insert(d);
        }
    }
    Ok(free)
}

/// 0 for today's Anki day, 1 for yesterday, ... (by the rollover hour).
fn days_ago(ts: f64, cutoff: i64) -> i64 {
    ((cutoff as f64 - 1.0 - ts) / DAY_SECS as f64).floor() as i64
}

fn local(ts: i64) -> chrono::DateTime<chrono::Local> {
    chrono::Local.timestamp_opt(ts, 0).single().unwrap_or_else(chrono::Local::now)
}

/// The calendar date of an Anki day.
fn day_date(days: i64, cutoff: i64) -> NaiveDate {
    local(cutoff - days * DAY_SECS - DAY_SECS / 2).date_naive()
}

// ---------- how well cards are remembered (memory.py) ----------

fn number_after(re: &Regex, data: &str) -> Option<f64> {
    re.captures(data).and_then(|c| c[1].parse::<f64>().ok())
}

fn stability(data: &str) -> Option<f64> {
    static RE: std::sync::OnceLock<Regex> = std::sync::OnceLock::new();
    if data.is_empty() {
        return None;
    }
    let re = RE.get_or_init(|| Regex::new(r#""s"\s*:\s*(-?[0-9.]+(?:[eE][-+]?\d+)?)"#).unwrap());
    if re.is_match(data) {
        return number_after(re, data).filter(|&s| s > 0.0);
    }
    serde_json::from_str::<Value>(data)
        .ok()
        .and_then(|v| v.get("s").and_then(Value::as_f64))
        .filter(|&s| s > 0.0)
}

fn retrievability(stability: f64, elapsed: f64, data: &str) -> f64 {
    static RE: std::sync::OnceLock<Regex> = std::sync::OnceLock::new();
    let re = RE.get_or_init(|| Regex::new(r#""decay"\s*:\s*([0-9.]+(?:[eE][-+]?\d+)?)"#).unwrap());
    let decay = number_after(re, data).filter(|&d| d > 0.0 && d < 1.0).unwrap_or(DEFAULT_DECAY);
    let factor = STABILITY_RECALL.powf(-1.0 / decay) - 1.0;
    (1.0 + factor * elapsed / stability).powf(-decay)
}

fn median(values: &[f64]) -> f64 {
    let mut v = values.to_vec();
    v.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    let mid = v.len() / 2;
    if v.len() % 2 == 1 {
        v[mid]
    } else {
        (v[mid - 1] + v[mid]) / 2.0
    }
}

/// Python's round(x, digits): by the decimal value the float really holds,
/// halves to even. (Scaling it first turned 870.549999... into a tie.)
fn round_to(x: f64, digits: i32) -> f64 {
    format!("{:.*}", digits.max(0) as usize, x).parse().unwrap_or(x)
}

// ---------- trees (forest_data.py) ----------

type Tree = Map<String, Value>;

fn ago(t: &Tree) -> i64 {
    t["ago"].as_i64().unwrap_or(0)
}

fn seed(day: i64) -> i64 {
    let digest = Sha1::digest(format!("anki-forest-{day}").as_bytes());
    (u32::from_be_bytes([digest[0], digest[1], digest[2], digest[3]]) & 0x7FFF_FFFF) as i64
}

#[allow(clippy::too_many_arguments)]
fn make_tree(day: i64, ago: i64, date: NaiveDate, n: i64, stage: i64, health: i64, remembered: f64, strength: f64,
             struggling: i64, measured: bool) -> Tree {
    let seed = seed(day);
    let mut t = Map::new();
    t.insert("day".into(), json!(day));
    t.insert("ago".into(), json!(ago));
    t.insert("date".into(), json!(date.format("%Y-%m-%d").to_string()));
    t.insert("n".into(), json!(n));
    t.insert("stage".into(), json!(stage));
    let size = if n < CROWN_SIZE_CARDS.0 { 0 } else if n < CROWN_SIZE_CARDS.1 { 1 } else { 2 };
    t.insert("size".into(), json!(size));
    t.insert("health".into(), json!(health));
    t.insert("kind".into(), json!(if (seed % 100) < PINE_PERCENT as i64 { 1 } else { 0 }));
    t.insert("seed".into(), json!(seed));
    t.insert("remembered".into(), json!(round_to(remembered, 3)));
    t.insert("strength".into(), json!(round_to(strength, 1)));
    t.insert("struggling".into(), json!(struggling));
    t.insert("measured".into(), json!(measured));
    t
}

fn stage_of(strengths: &[f64], learning_share: f64, is_today: bool) -> i64 {
    if is_today {
        return SEEDLING;
    }
    if strengths.is_empty() || learning_share > SAPLING_LEARNING_SHARE {
        return SAPLING;
    }
    let m = median(strengths);
    if m >= ANCIENT_DAYS {
        ANCIENT
    } else if m >= OLD_DAYS {
        OLD
    } else if m >= MATURE_DAYS {
        MATURE
    } else {
        YOUNG
    }
}

fn health_of(struggling_share: f64) -> i64 {
    HEALTH_THRESHOLDS.iter().filter(|&&t| struggling_share >= t).count() as i64
}

/// (current streak, longest streak) in days studied; a streak survives until
/// today ends, and over `free` days, which it passes without growing.
fn streaks(review_days: &HashSet<i64>, free: &HashSet<i64>) -> (i64, i64) {
    if review_days.is_empty() {
        return (0, 0);
    }
    let (mut current, mut d) = (0, 0);
    while review_days.contains(&d) || free.contains(&d) || d == 0 {
        current += review_days.contains(&d) as i64;
        d += 1;
    }
    let (mut longest, mut run) = (0, 0);
    let max = *review_days.iter().max().unwrap();
    for d in (0..=max).rev() {
        run = if review_days.contains(&d) {
            run + 1
        } else if free.contains(&d) {
            run
        } else {
            0
        };
        longest = longest.max(run);
    }
    (current, longest)
}

/// (ago of the day that ended the break, its length) for each stretch of at
/// least BREAK_DAYS days without reviews, oldest first.
fn breaks(review_days: &HashSet<i64>, oldest: i64) -> Vec<(i64, i64)> {
    let mut out = Vec::new();
    let mut gap = 0;
    for d in (0..=oldest).rev() {
        if review_days.contains(&d) {
            if gap >= BREAK_DAYS {
                out.push((d, gap));
            }
            gap = 0;
        } else {
            gap += 1;
        }
    }
    out
}

/// Mark each break on the first tree planted after it (forest_data._ponds).
fn ponds(trees: &mut [Tree], breaks: &[(i64, i64)], cutoff: i64) {
    let mut ponds: Vec<[i64; 4]> = Vec::new(); // tree after it, days away, began, ended
    for &(resumed, length) in breaks {
        let i = trees.iter().position(|t| ago(t) <= resumed).unwrap_or(trees.len()) as i64;
        if let Some(last) = ponds.last_mut().filter(|p| i <= p[0] + 1) {
            last[1] += length;
            last[3] = resumed + 1;
        } else {
            ponds.push([i, length, resumed + length, resumed + 1]);
        }
    }
    let date = |d: i64| day_date(d, cutoff).format("%Y-%m-%d").to_string();
    // oldest first, each by the trees planted before it, so that what comes later never changes it:
    // one pond for each TREES_PER_POND trees before it (one at least)
    let mut kept = 0;
    for [i, days, began, ended] in ponds {
        if kept >= (i / TREES_PER_POND).max(1) {
            continue;
        }
        kept += 1;
        let n = trees.len();
        let t = &mut trees[(i as usize).min(n - 1)];
        t.insert("gap".into(), json!(days));
        t.insert("gap_from".into(), json!(date(began)));
        t.insert("gap_to".into(), json!(date(ended)));
    }
}

struct Forest {
    trees: Vec<Tree>,
    stats: Map<String, Value>,
}

#[derive(Default)]
struct Cohort {
    n: i64,
    learning: i64,
    strengths: Vec<f64>,
    struggling: i64,
    r: Vec<f64>,
    suspended: i64,
}

fn build_forest(rows: &Rows, at: Moment, counts_from: Option<i64>) -> Forest {
    let mut cohorts: BTreeMap<i64, Cohort> = BTreeMap::new();
    for (cid, ctype, queue, ivl, data) in &rows.cards {
        let first_last = rows.first_last.get(cid);
        let first_ms = first_last.map_or(*cid, |fl| fl.0);
        let d = days_ago(first_ms as f64 / 1000.0, at.cutoff);
        if d < 0 {
            continue;
        }
        let c = cohorts.entry(d).or_default();
        c.n += 1;
        let stab = stability(data);
        if *ctype == 1 {
            c.learning += 1;
        } else {
            c.strengths.push(stab.unwrap_or((*ivl).max(0) as f64));
        }
        if *queue == -1 {
            c.suspended += 1;
            continue;
        }
        if *ctype == 3 || rows.recent_lapses.contains(cid) {
            c.struggling += 1;
        }
        if let (Some(stab), Some(fl)) = (stab, first_last) {
            let elapsed = ((at.now - fl.1 as f64 / 1000.0) / DAY_SECS as f64).max(0.0);
            c.r.push(retrievability(stab, elapsed, data));
        }
    }
    let mut leeches: HashMap<i64, i64> = HashMap::new();
    for cid in &rows.leeches {
        let first = rows.first_last.get(cid).map_or(*cid, |fl| fl.0);
        let d = days_ago(first as f64 / 1000.0, at.cutoff);
        if d >= 0 {
            *leeches.entry(d).or_insert(0) += 1;
        }
    }

    let mut trees = Vec::new();
    for (&d, c) in cohorts.iter().rev() {
        // oldest first
        let n = c.n;
        let active = n - c.suspended;
        let stage = stage_of(&c.strengths, c.learning as f64 / n as f64, d == 0);
        let health = if active > 0 && stage >= HEALTH_MIN_STAGE {
            health_of(c.struggling as f64 / active as f64)
        } else {
            0
        };
        let strength = if c.strengths.is_empty() { 0.0 } else { round_to(median(&c.strengths), 1) };
        let measured = active > 0 && c.r.len() as f64 >= active as f64 / 2.0;
        let remembered = if !c.r.is_empty() {
            c.r.iter().sum::<f64>() / c.r.len() as f64
        } else if active > 0 {
            1.0 - c.struggling as f64 / active as f64
        } else {
            1.0
        };
        let mut t = make_tree(at.today - d, d, day_date(d, at.cutoff), n, stage, health, remembered, strength,
                              c.struggling, measured);
        t.insert("mature".into(), json!(c.strengths.iter().filter(|&&s| s >= MATURE_DAYS).count()));
        if c.suspended > 0 {
            t.insert("suspended".into(), json!(c.suspended));
        }
        if let Some(&l) = leeches.get(&d).filter(|&&l| l > 0) {
            t.insert("leeches".into(), json!(l));
        }
        trees.push(t);
    }
    if let Some(oldest) = trees.first().map(ago) {
        // (with a start date whose trees from before it are kept, only the breaks from then on)
        let b = breaks(&rows.review_days, counts_from.map_or(oldest, |c| oldest.min(c)));
        ponds(&mut trees, &b, at.cutoff);
    }
    let (current, longest) = streaks(&rows.review_days, &HashSet::new());
    let stats = make_stats(&trees, current, longest, rows.total_reviews, rows.today_reviews);
    Forest { trees, stats }
}

fn make_stats(trees: &[Tree], streak: i64, longest: i64, reviews: i64, today_reviews: i64) -> Map<String, Value> {
    let count = |f: &dyn Fn(&Tree) -> bool| trees.iter().filter(|t| f(t)).count();
    let stage = |t: &Tree| t["stage"].as_i64().unwrap_or(0);
    let int = |t: &Tree, k: &str| t.get(k).and_then(Value::as_i64).unwrap_or(0);
    let last = trees.last();
    let planted_today = last.is_some_and(|t| ago(t) == 0);
    let mut s = Map::new();
    s.insert("trees".into(), json!(trees.len()));
    s.insert("cards".into(), json!(trees.iter().map(|t| int(t, "n")).sum::<i64>()));
    s.insert("ancient".into(), json!(count(&|t| stage(t) == ANCIENT)));
    s.insert("old".into(), json!(count(&|t| stage(t) == OLD)));
    s.insert("young".into(), json!(count(&|t| stage(t) == YOUNG)));
    s.insert("yellowing".into(), json!(count(&|t| int(t, "health") > 0)));
    s.insert("streak".into(), json!(streak));
    s.insert("longest_streak".into(), json!(longest));
    s.insert("reviews".into(), json!(reviews));
    s.insert("today_reviews".into(), json!(today_reviews));
    s.insert("forest_age".into(), json!(trees.first().map_or(0, ago)));
    s.insert("oldest_date".into(), trees.first().map_or(Value::Null, |t| t["date"].clone()));
    s.insert("planted_today".into(), json!(planted_today));
    s.insert("today_cards".into(), json!(if planted_today { int(last.unwrap(), "n") } else { 0 }));
    s.insert("ponds".into(), json!(count(&|t| t.get("gap").is_some())));
    s.insert("mature_cards".into(), json!(trees.iter().map(|t| int(t, "mature")).sum::<i64>()));
    s
}

/// Everything older than the newest MAX_INDIVIDUAL_TREES trees, as one summary
/// the page draws as the deep forest.
fn merge_old(trees: Vec<Tree>) -> (Vec<Tree>, Value) {
    if trees.len() <= MAX_INDIVIDUAL_TREES {
        return (trees, Value::Null);
    }
    let mut trees = trees;
    let kept = trees.split_off(trees.len() - MAX_INDIVIDUAL_TREES);
    let old = trees;
    let merged = json!({
        "count": old.len(),
        "cards": old.iter().map(|t| t["n"].as_i64().unwrap_or(0)).sum::<i64>(),
        "ancient": old.iter().filter(|t| t["stage"].as_i64() == Some(ANCIENT)).count(),
        "ponds": old.iter().filter(|t| t.get("gap").is_some()).count(),
        "from_date": old[0]["date"],
        "to_date": old[old.len() - 1]["date"],
        "from_ago": ago(&old[0]),
        "to_ago": ago(&old[old.len() - 1]),
    });
    (kept, merged)
}

// ---------- events (events.py, Peaceful) ----------

/// The trees, each whose day was a big jump in new cards marked `big` (what it beat).
fn mark_big_days(trees: &[Tree]) -> Vec<Tree> {
    let mut out = Vec::with_capacity(trees.len());
    for (i, t) in trees.iter().enumerate() {
        let mut t = t.clone();
        t.remove("big");
        if i >= BIG_DAY_HISTORY {
            let mut best = 0;
            let mut j = i as i64 - 1;
            while j >= 0 && ago(&trees[j as usize]) <= ago(&t) + BIG_DAY_WINDOW {
                best = best.max(trees[j as usize]["n"].as_i64().unwrap_or(0));
                j -= 1;
            }
            let n = t["n"].as_i64().unwrap_or(0);
            if best > 0 && n as f64 >= best as f64 * BIG_DAY_JUMP && n >= best + BIG_DAY_MORE {
                t.insert("big".into(), json!(best));
            }
        }
        out.push(t);
    }
    out
}

fn nature_level(value: &str) -> &'static str {
    match value {
        "wild" => "wild",
        "merciless" => "merciless",
        _ => "peaceful",
    }
}

/// The bad habits' marks, each on or off (events.MARKS).
pub const MARKS: [&str; 3] = ["crows", "grass", "tumbleweeds"];
/// What Customize can change in a level (events.NUMBERS): key, the level it belongs to (None:
/// every level's), its own value, lowest, highest.
pub const NUMBERS: [(&str, Option<&str>, i64, i64, i64); 4] = [
    ("strike_after", Some("merciless"), 1, 1, 14), // days missed in a row before the asteroid strikes
    ("fire_from", Some("wild"), FIRE_FROM, 1, 14), // the day missed in a row the fire breaks out on
    ("fire_heal", Some("wild"), FIRE_HEAL_DAYS, 1, 30), // days of study that put it out
    ("grass_after", None, STAGNANT_AFTER, 3, 60),  // days without new cards before the grass grows
];

/// A level with what Customize changed in it (events.rules).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Rules {
    pub crows: bool,
    pub grass: bool,
    pub tumbleweeds: bool,
    pub strike_after: i64,
    pub fire_from: i64,
    pub fire_heal: i64,
    pub grass_after: i64,
}

impl Rules {
    /// What a level is, as Customize shows it (events.own_rules).
    pub fn own(level: &str) -> Rules {
        let marks = nature_level(level) != "peaceful";
        Rules { crows: marks, grass: marks, tumbleweeds: marks, strike_after: 1, fire_from: FIRE_FROM,
                fire_heal: FIRE_HEAL_DAYS, grass_after: STAGNANT_AFTER }
    }

    /// The level with the config's `nature_custom` on top: known keys only, marks as booleans,
    /// numbers whole and in range, and only those the level has a use for (events.custom_values).
    pub fn of(level: &str, custom: &Value) -> Rules {
        let level = nature_level(level);
        let mut r = Rules::own(level);
        let Some(raw) = custom.as_object() else { return r };
        for (key, value) in raw {
            if let (Some(on), Some(mark)) = (value.as_bool(), r.mark_mut(key)) {
                *mark = on;
            } else if let Some(&(_, belongs, _, lo, hi)) = NUMBERS.iter().find(|n| n.0 == key) {
                // (a whole number: not 3.0, nor true)
                let Some(n) = value.as_i64() else { continue };
                if belongs.is_none_or(|b| b == level) && (lo..=hi).contains(&n) {
                    *r.number_mut(key).unwrap() = n;
                }
            }
        }
        r
    }

    fn mark_mut(&mut self, key: &str) -> Option<&mut bool> {
        match key {
            "crows" => Some(&mut self.crows),
            "grass" => Some(&mut self.grass),
            "tumbleweeds" => Some(&mut self.tumbleweeds),
            _ => None,
        }
    }

    /// A number of Customize's, by its key (NUMBERS).
    pub fn number(&self, key: &str) -> i64 {
        let mut r = *self;
        r.number_mut(key).map_or(0, |n| *n)
    }

    fn number_mut(&mut self, key: &str) -> Option<&mut i64> {
        match key {
            "strike_after" => Some(&mut self.strike_after),
            "fire_from" => Some(&mut self.fire_from),
            "fire_heal" => Some(&mut self.fire_heal),
            "grass_after" => Some(&mut self.grass_after),
            _ => None,
        }
    }

    /// What differs from the level's own, as the config keeps it (`nature_custom`).
    pub fn custom(&self, level: &str) -> Value {
        let own = Rules::own(level);
        let level = nature_level(level);
        let mut out = Map::new();
        for (key, mine, theirs) in [("crows", self.crows, own.crows), ("grass", self.grass, own.grass),
                                    ("tumbleweeds", self.tumbleweeds, own.tumbleweeds)] {
            if mine != theirs {
                out.insert(key.into(), json!(mine));
            }
        }
        for (key, belongs, own_value, _, _) in NUMBERS {
            let mine = self.number(key);
            if belongs.is_none_or(|b| b == level) && mine != own_value {
                out.insert(key.into(), json!(mine));
            }
        }
        Value::Object(out)
    }
}

fn iso(date: NaiveDate) -> String {
    date.format("%Y-%m-%d").to_string()
}

// What has shown, so it shows again after a restart while the review log is
// still on its way (events_state._shows and friends).

/// The day (ISO) of the last `kind` shown: a strike, a fire, its smoke, a doom.
fn last_shown(memory: &Value, kind: &str) -> Option<String> {
    let shown = memory.get("shown").and_then(|s| s.get(kind)).and_then(Value::as_str);
    let seen = if kind == "strike" { memory.get("strike_seen").and_then(Value::as_str) } else { None };
    [shown, seen]
        .into_iter()
        .flatten()
        .filter(|d| d.starts_with(|c: char| c.is_ascii_digit()))
        .max()
        .map(str::to_string)
}

/// Whether the strike of `key` (its ISO date) has played: it, or a later one.
fn strike_seen(memory: &Value, key: &str) -> bool {
    memory["strike_seen"].as_str().is_some_and(|seen| key <= seen)
}

/// The strike of `key` has played (the app's page has shown it): it plays
/// once, and every strike before it with it (events_state.mark_seen).
pub fn mark_strike_seen(memory: &mut Value, key: &str, today: i64) {
    if !memory.is_object() {
        *memory = json!({});
    }
    if !strike_seen(memory, key) {
        memory["strike_seen"] = json!(key);
    }
    memory["strike_seen_day"] = json!(today);
}

fn remember_shown(memory: &mut Value, kind: &str, day: &str) {
    if memory.get("shown").and_then(|s| s.get(kind)).and_then(Value::as_str) == Some(day) {
        return;
    }
    if !memory.get("shown").is_some_and(Value::is_object) {
        memory["shown"] = json!({});
    }
    memory["shown"][kind] = json!(day);
}

/// The day (ISO) the rule that makes strikes - the level, and on Merciless its
/// Strikes after - last changed, or None if it hasn't since this was first
/// kept (events_state.strike_rule_since). Nature is read from the days
/// studied, so a change goes back in time: a strike it makes of a past break
/// is no news.
fn strike_rule_since(memory: &mut Value, level: &str, after: i64, today: &str) -> Option<String> {
    let rule = if level == "merciless" { format!("merciless:{after}") } else { level.to_string() };
    let kept = memory.get("strike_rule").filter(|v| v.is_object()).cloned();
    if let Some(kept) = &kept {
        if kept["rule"] == rule.as_str() {
            return kept["since"].as_str().map(str::to_string);
        }
    }
    let since = kept.map(|_| today.to_string()); // (the first look: nothing changed yet)
    memory["strike_rule"] = json!({ "rule": rule, "since": since });
    since
}

/// Whether `kind` of `day` shows: once the review log is all there it does
/// (and is remembered); before that, only if it showed already.
fn shows(memory: &mut Value, kind: &str, day: &str, settled: bool) -> bool {
    if !settled {
        return last_shown(memory, kind).as_deref() == Some(day);
    }
    remember_shown(memory, kind, day);
    true
}

/// The strikes that don't come yet: until the review log is all there, any
/// newer than the last one shown.
fn held(days: &HashSet<i64>, after: i64, settled: bool, memory: &Value, date: &dyn Fn(i64) -> String) -> HashSet<i64> {
    if settled {
        return HashSet::new();
    }
    let last = last_shown(memory, "strike");
    strikes(days, after).into_iter().filter(|&d| last.as_ref().is_none_or(|l| date(d) > *l)).collect()
}

/// (oldest missed day, newest missed day) for each run of days without
/// reviews, oldest first; today is left out, not being over.
fn runs(days: &HashSet<i64>, oldest: i64) -> Vec<(i64, i64)> {
    let (mut out, mut start) = (Vec::new(), None);
    for d in (1..=oldest).rev() {
        if days.contains(&d) {
            if let Some(s) = start.take() {
                out.push((s, d + 1));
            }
        } else if start.is_none() {
            start = Some(d);
        }
    }
    if let Some(s) = start {
        out.push((s, 1));
    }
    out
}

/// The days Merciless's asteroid struck, oldest first: the `after`-th day of
/// each run of days without reviews since you first studied - one strike a
/// run, and none for a run shorter than that.
fn strikes(days: &HashSet<i64>, after: i64) -> Vec<i64> {
    match days.iter().max() {
        None => vec![],
        Some(&max) => runs(days, max.min(LOOKBACK_DAYS))
            .into_iter()
            .filter(|(start, end)| start - end + 1 >= after)
            .map(|(start, _)| start - (after - 1))
            .collect(),
    }
}

/// The run of review days that ended just before the break containing `ago`.
fn streak_before(days: &HashSet<i64>, ago: i64) -> i64 {
    let mut d = ago;
    while !days.contains(&d) && d < LOOKBACK_DAYS {
        d += 1;
    }
    let mut run = 0;
    while days.contains(&(d + run)) {
        run += 1;
    }
    run
}

struct Crater {
    ago: i64,
    lost: usize,
    streak: i64,
    /// The trees it took (the latest strike's only, to play it).
    before: Vec<Tree>,
}

struct Strikes {
    hits: Vec<i64>,
    trees: Vec<Tree>,
    craters: Vec<Crater>,
    latest: Option<Crater>,
    doom: Option<Value>,
}

/// What Merciless does: a strike for every run of `after` missed days (but
/// those `held`), the forest starting again after the latest; and the asteroid
/// on its way on each day of a run without reviews, today counted while it has
/// none, until it strikes (`doom`: `missed` days of `grace`, `left` after
/// today) (events.merciless).
fn merciless(trees: &[Tree], days: &HashSet<i64>, held: &HashSet<i64>, after: i64) -> Strikes {
    let hits: Vec<i64> = strikes(days, after).into_iter().filter(|d| !held.contains(d)).collect();
    // (events._wipe)
    let (mut craters, mut latest, mut prev): (Vec<Crater>, Option<Crater>, Option<i64>) = (vec![], None, None);
    for &hit in &hits {
        let before: Vec<Tree> =
            trees.iter().filter(|t| ago(t) >= hit && prev.is_none_or(|p| ago(t) < p)).cloned().collect();
        let lost = before.len();
        prev = Some(hit);
        if lost > 0 {
            let streak = streak_before(days, hit);
            if hit <= CRATER_GONE_DAYS {
                craters.push(Crater { ago: hit, lost, streak, before: vec![] });
            }
            latest = Some(Crater { ago: hit, lost, streak, before });
        }
    }
    let mut kept: Vec<Tree> = trees.iter().filter(|t| hits.last().is_none_or(|&h| ago(t) < h)).cloned().collect();
    if !hits.is_empty() {
        // the break that struck is marked by its crater: no pond for it in the new forest
        if let Some(first) = kept.first_mut() {
            first.remove("gap");
        }
    }
    let missed = missed_now(days);
    let doom = (!days.is_empty() && !days.contains(&0) && (1..=after).contains(&missed))
        .then(|| json!({ "missed": missed, "grace": after, "left": after - missed }));
    Strikes { doom, hits, trees: kept, craters, latest }
}

struct FireState {
    share: f64,
    healed: i64,
    missed: i64,
    began: Option<i64>,
    epoch: i64,
    out: bool,
    news: bool,
}

/// Wild's fire as the days studied leave it (events.fire_state).
fn fire_state(days: &HashSet<i64>, fire_from: i64, heal: i64) -> Option<FireState> {
    let max = *days.iter().max()?;
    let (mut share, mut healed, mut run, mut missed, mut began, mut epoch, mut out) = (0.0, 0, 0, 0, None, 0, false);
    for d in (0..=max.min(LOOKBACK_DAYS)).rev() {
        if days.contains(&d) {
            run = 0;
            if share != 0.0 {
                healed += 1;
                if healed >= heal {
                    share = 0.0;
                    out = d == 0;
                }
            }
        } else if d != 0 {
            run += 1;
            out = false;
            if run >= fire_from {
                if share == 0.0 {
                    let b = d + run - 1;
                    began = Some(b);
                    epoch = days.iter().filter(|&&x| x > b).count() as i64;
                    missed = 0;
                }
                share = f64::min(FIRE_MAX, f64::max(share, FIRE_PER_DAY * (run - fire_from + 1) as f64));
                healed = 0;
                missed = missed.max(run);
            }
        }
    }
    if share == 0.0 && !out {
        return None;
    }
    let news = share != 0.0 && (healed == 0 || (healed == 1 && days.contains(&0)));
    Some(FireState { share, healed, missed, began, epoch, out, news })
}

/// Days in a row without reviews up to now, counting today while it has none.
fn missed_now(days: &HashSet<i64>) -> i64 {
    let mut run = 0;
    while run < LOOKBACK_DAYS && !days.contains(&run) {
        run += 1;
    }
    run
}

/// Python's zlib.crc32.
fn crc32(bytes: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for &b in bytes {
        crc ^= b as u32;
        for _ in 0..8 {
            crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
        }
    }
    !crc
}

/// Python's round() to a whole number: halves to even.
fn round_even(x: f64) -> i64 {
    let r = x.round();
    if (x - x.trunc()).abs() == 0.5 && r % 2.0 != 0.0 {
        (r - x.signum()) as i64
    } else {
        r as i64
    }
}

/// The indexes of the trees a fire of `share` takes: among those that stood
/// when the break began, of the newest `limit`, picked by lot - the same ones
/// every day of it (events._fire_lot).
fn fire_lot(trees: &[Tree], share: f64, began: i64, epoch: i64, limit: Option<usize>) -> HashSet<usize> {
    let from = limit.map_or(0, |l| trees.len().saturating_sub(l));
    let mut pool: Vec<usize> = (from..trees.len()).filter(|&i| ago(&trees[i]) > began).collect();
    if pool.is_empty() {
        return HashSet::new();
    }
    let n = (round_even(share * pool.len() as f64).max(1) as usize).min(pool.len());
    let lot = |i: &usize| {
        let t = &trees[*i];
        let seed = t.get("seed").and_then(Value::as_i64).unwrap_or_else(|| ago(t));
        crc32(format!("fire|{seed}|{epoch}").as_bytes())
    };
    pool.sort_by_key(lot);
    pool.into_iter().take(n).collect()
}

/// The trees with Wild's fire on them (`burn`, 1 while it blazes and less
/// each day you study), or the day before one breaks out its `smoke`, and
/// what the page says of it (events.set_fire).
fn set_fire(trees: &[Tree], days: &HashSet<i64>, limit: Option<usize>, fire_from: i64, heal: i64)
            -> (Vec<Tree>, Option<Value>) {
    let mark = |picked: &HashSet<usize>, key: &str, value: Value| -> Vec<Tree> {
        trees
            .iter()
            .enumerate()
            .map(|(i, t)| {
                let mut t = t.clone();
                if picked.contains(&i) {
                    t.insert(key.into(), value.clone());
                }
                t
            })
            .collect()
    };
    let Some(st) = fire_state(days, fire_from, heal) else {
        // smoke: fire_from - 1 days missed, today none yet (events.smoke_state)
        let run = missed_now(days) - 1;
        if days.is_empty() || run != fire_from - 1 {
            return (trees.to_vec(), None);
        }
        let epoch = days.iter().filter(|&&x| x > run).count() as i64;
        let smoking = fire_lot(trees, FIRE_PER_DAY, run, epoch, limit);
        let info = json!({ "left": 0, "trees": 0, "missed": fire_from - 1, "began": run, "out": false,
                           "news": false, "smoke": smoking.len(), "from": fire_from, "heal": heal });
        return (mark(&smoking, "smoke", json!(1)), Some(info));
    };
    let mut info = json!({ "left": 0, "trees": 0, "missed": st.missed, "began": st.began, "out": st.out,
                           "news": st.news, "smoke": 0, "from": fire_from, "heal": heal });
    if st.share == 0.0 {
        return (trees.to_vec(), Some(info));
    }
    let burning = fire_lot(trees, st.share, st.began.unwrap_or(0), st.epoch, limit);
    let burn = round_to(1.0 - st.healed as f64 / heal as f64, 3);
    info["left"] = json!(heal - st.healed);
    info["trees"] = json!(burning.len());
    (mark(&burning, "burn", json!(burn)), Some(info))
}

/// 0, or how tall the grass has grown (up to 1) after weeks without new
/// cards while still reviewing (events.stagnation).
fn stagnation(trees: &[Tree], days: &HashSet<i64>, after: i64) -> f64 {
    let Some(newest) = trees.last() else { return 0.0 };
    if !(0..STAGNANT_REVIEWING).any(|d| days.contains(&d)) {
        return 0.0; // not reviewing either: that is a break, not coasting
    }
    let idle = ago(newest);
    if idle < after {
        return 0.0;
    }
    f64::min(1.0, (idle - after + 1) as f64 / (STAGNANT_FULL - STAGNANT_AFTER + 1) as f64)
}

/// Whether any new card is left to learn (suspended ones don't count).
fn has_new_cards(col: &Collection, in_decks: &str) -> Result<bool> {
    Ok(col.storage.db().query_row(
        &format!("select exists (select 1 from cards c where c.type = 0 and c.queue != -1{in_decks})"),
        [],
        |r| r.get(0),
    )?)
}

/// The overdue reviews, how deep in review hell they put you, and whether
/// today is the day you cleared them (events_state._backlog).
fn backlog(col: &Collection, memory: &mut Value, at: Moment, scope: &Scope) -> Result<Map<String, Value>> {
    let db = col.storage.db();
    let (in_decks, only) = (&scope.in_decks, &scope.only);
    let overdue: i64 = db.query_row(
        &format!(
            "select count() from cards c where {HAS_DUE_DAY} and ({HOME_DUE}) < ?1{in_decks}"
        ),
        [at.today],
        |r| r.get(0),
    )?;
    let mut counts = Vec::new();
    {
        let mut st = db.prepare(&format!(
            "select (?1 - 1 - id / 1000) / {DAY_SECS}, count() from revlog \
             where {ANSWERED} and id >= ?2 and id < ?3{only} group by 1"
        ))?;
        let from = (at.cutoff - (REVIEW_HELL_USUAL_DAYS + 1) * DAY_SECS) * 1000;
        let mut rows = st.query([at.cutoff, from, (at.cutoff - DAY_SECS) * 1000])?;
        while let Some(r) = rows.next()? {
            counts.push(r.get::<_, i64>(1)? as f64);
        }
    }
    let studied: Vec<f64> = counts.into_iter().filter(|&n| n > 0.0).collect();
    let usual = if studied.is_empty() { 0.0 } else { median(&studied) };
    let limit = f64::max(REVIEW_HELL_MIN as f64, REVIEW_HELL_TIMES as f64 * usual);
    let hell = if overdue as f64 <= limit { 0.0 } else { f64::min(1.0, overdue as f64 / limit - 1.0) };
    let day = |memory: &Value, key: &str| memory.get(key).and_then(Value::as_i64);
    let (hell_day, cleared_day) = (day(memory, "hell_day"), day(memory, "backlog_cleared"));
    let cleared = cleared_day == Some(at.today)
        || (overdue == 0
            && hell_day.is_some_and(|h| (0..=BACKLOG_CLEARED_WITHIN).contains(&(at.today - h)))
            && cleared_day.is_none_or(|c| c < hell_day.unwrap()));
    for (key, on) in [("hell_day", hell > 0.0), ("backlog_cleared", cleared)] {
        if on && day(memory, key) != Some(at.today) {
            memory[key] = json!(at.today);
        }
    }
    if hell > 0.0 && memory.get("hell_level").and_then(Value::as_f64) != Some(round_to(hell, 3)) {
        memory["hell_level"] = json!(round_to(hell, 3));
    }
    let mut out = Map::new();
    out.insert("overdue".into(), json!(overdue));
    out.insert("usual".into(), json!(round_even(usual)));
    out.insert("hell".into(), json!(round_to(hell, 3)));
    out.insert("cleared".into(), json!(cleared));
    if cleared {
        let level = memory.get("hell_level").and_then(Value::as_f64).filter(|&l| l > 0.0 && l <= 1.0);
        out.insert("was".into(), json!(level.unwrap_or(0.5)));
    }
    Ok(out)
}

// ---------- animals and anniversaries (milestones.py) ----------

/// The milestone animals these numbers bring (milestones.VISITORS), in order.
fn earned(s: &Map<String, Value>) -> Vec<&'static str> {
    let int = |k: &str| s.get(k).and_then(Value::as_i64).unwrap_or(0);
    let longest = int("longest_streak");
    [
        ("rabbit", int("trees") >= RABBIT_TREES),
        ("deer", longest >= DEER_STREAK),
        ("fox", int("reviews") >= FOX_REVIEWS),
        ("owl", int("ancient") >= 1),
        ("heron", int("ponds") >= 1),
        ("stag", longest >= STAG_STREAK),
        ("cabin", int("forest_age") >= CABIN_AGE_DAYS),
        ("bear", longest >= BEAR_STREAK),
        ("squirrel", int("mature_cards") >= SQUIRREL_MATURE),
        ("eagle", int("mature_cards") >= EAGLE_MATURE),
    ]
    .into_iter()
    .filter_map(|(key, here)| here.then_some(key))
    .collect()
}

const ANIMALS: [&str; 10] = ["rabbit", "deer", "fox", "owl", "heron", "stag", "cabin", "bear", "squirrel", "eagle"];

/// Every animal that has come to the forest `key` ("all", or the day an
/// asteroid began it again), remembered in `memory`: once come, an animal
/// stays, and is new on the day it came. The first look at a forest takes
/// in the animals it already has without announcing them
/// (events_state._animals, milestones.arrivals and visitors).
fn animals(memory: &mut Value, key: &str, stats: &Map<String, Value>, today: i64) -> Vec<Value> {
    let every = memory.get("animals").filter(|v| v.is_object()).cloned().unwrap_or_else(|| json!({}));
    let known = every.get(key).filter(|v| v.is_object()).cloned();
    let first = known.is_none();
    let mut arrived: Map<String, Value> = known
        .and_then(|v| v.as_object().cloned())
        .unwrap_or_default()
        .into_iter()
        .filter(|(_, v)| v.is_null() || v.is_i64())
        .collect();
    for animal in earned(stats) {
        if !arrived.contains_key(animal) {
            arrived.insert(animal.into(), if first { Value::Null } else { json!(today) });
        }
    }
    if every.get(key) != Some(&Value::Object(arrived.clone())) {
        let mut every = every;
        every[key] = Value::Object(arrived.clone());
        memory["animals"] = every;
    }
    ANIMALS
        .iter()
        .filter_map(|&a| {
            let day = arrived.get(a)?;
            Some(json!({ "key": a, "new": day.as_i64() == Some(today), "day": day }))
        })
        .collect()
}

// ---------- the study heatmap (payload._calendar, study_log, milestones.animal_days) ----------

// How many days ahead the heatmap counts the cards due (payload.CALENDAR_DUE_DAYS).
const CALENDAR_DUE_DAYS: usize = 800;

/// What the heatmap is drawn from (web/calendar.js `cal`): each day's reviews and the time they
/// took from the first day studied to today, the cards due on each day from today on, the trees'
/// days, the day each animal came, the forest's ponds and the days with nothing due.
#[allow(clippy::too_many_arguments)]
fn calendar(col: &Collection, at: Moment, rows: &Rows, trees: &[Tree], visitors: &[Value], free: &HashSet<i64>,
            week_start: i64, scope: &Scope) -> Result<Value> {
    // the forest's own days, and how long they took; with a start date, your whole record all the
    // same (the add-on's default: Heatmap tab, "Show the reviews from before it"), the day the
    // forest began marked - or, its trees from before it kept, the day its ponds count from (its
    // animals from all of it, every day being the forest's)
    let (mut day_reviews, mut day_time) = (rows.day_reviews.clone(), rows.day_time.clone());
    let own = &rows.day_reviews;
    let (mut forest_start, mut counts_from) = (Value::Null, Value::Null);
    if let Some(counted) = scope.counted {
        counts_from = json!(iso(day_date(counted, at.cutoff)));
    } else if let Some(start) = scope.start_ago {
        forest_start = json!(iso(day_date(start, at.cutoff)));
        (day_reviews, day_time) = day_counts(col, at.cutoff, &scope.only, 0)?;
    }
    let oldest = day_reviews.keys().copied().max().unwrap_or(0);
    let days: Vec<i64> = (0..=oldest).rev().map(|d| day_reviews.get(&d).copied().unwrap_or(0)).collect();
    let time: Vec<i64> = (0..=oldest).rev().map(|d| day_time.get(&d).copied().unwrap_or(0)).collect();
    let free_runs: Vec<[i64; 2]> = runs_of(free).into_iter().filter(|r| r[1] <= oldest).collect();
    Ok(json!({
        "view": "timeline", "shadeBy": "reviews", "weekStart": week_start,
        "start": iso(day_date(oldest, at.cutoff)), "days": days,
        "due": load_due(col, at.today, CALENDAR_DUE_DAYS, &scope.in_decks)?,
        "planted": trees.iter().map(|t| json!([ago(t), t["n"]])).collect::<Vec<_>>(),
        "animals": animal_days(visitors, trees, own, at.today),
        "time": time, "answerTime": [],
        "ponds": trees.iter().filter(|t| t.get("gap").is_some() && t.get("gap_from").is_some() && t.get("gap_to").is_some())
            .map(|t| json!([t["gap_from"], t["gap_to"]])).collect::<Vec<_>>(),
        "forestStart": forest_start, "hiddenBefore": null, "countsFrom": counts_from, "streakFromStart": false,
        "marks": [], "gone": [], "free": free_runs, "daysOff": [], "browse": true,
    }))
}

/// How many cards fall due on each of the `days` days from today (today first): overdue cards
/// and cards in learning count as today's; suspended and buried ones nowhere (study_log.load_due).
fn load_due(col: &Collection, today: i64, days: usize, in_decks: &str) -> Result<Vec<i64>> {
    let mut out = vec![0i64; days];
    let mut st = col.storage.db().prepare(&format!(
        "select c.queue, {HOME_DUE}, count() \
         from cards c where c.type != 0 and c.queue in (1, 2, 3, 4){in_decks} group by 1, 2"
    ))?;
    let mut rows = st.query([])?;
    while let Some(r) = rows.next()? {
        let (queue, due, n): (i64, i64, i64) = (r.get(0)?, r.get(1)?, r.get(2)?);
        // (learning is due by the clock: today)
        let ahead = if queue == 1 || due >= TIMESTAMP { 0 } else { (due - today).max(0) };
        if (ahead as usize) < days {
            out[ahead as usize] += n;
        }
    }
    Ok(out)
}

/// Days (as `ago`) in [older, newer] runs, oldest first (study_log.load_free_days' runs).
fn runs_of(days: &HashSet<i64>) -> Vec<[i64; 2]> {
    let mut sorted: Vec<i64> = days.iter().copied().collect();
    sorted.sort();
    let mut runs: Vec<[i64; 2]> = Vec::new();
    for d in sorted {
        match runs.last_mut() {
            Some(r) if r[0] == d - 1 => r[0] = d,
            _ => runs.push([d, d]),
        }
    }
    runs.reverse();
    runs
}

/// When each animal in the forest came, as days ago: from the history where its milestone can
/// be dated (the day a streak reached its length, the 50th tree, the 10,000th review, the first
/// pond, the forest's first birthday), else the day the forest saw it come (milestones.animal_days).
fn animal_days(visitors: &[Value], trees: &[Tree], day_reviews: &HashMap<i64, i64>, today: i64) -> Vec<Value> {
    let mut studied: Vec<i64> = day_reviews.iter().filter(|(_, &n)| n > 0).map(|(&d, _)| d).collect();
    studied.sort_by(|a, b| b.cmp(a)); // oldest first
    let (mut streak_at, mut run, mut last): (HashMap<i64, i64>, i64, Option<i64>) = (HashMap::new(), 0, None);
    for &d in &studied {
        run = if last.is_some_and(|l| l - d == 1) { run + 1 } else { 1 };
        last = Some(d);
        streak_at.entry(run).or_insert(d);
    }
    let mut all: Vec<i64> = day_reviews.keys().copied().collect();
    all.sort_by(|a, b| b.cmp(a));
    let (mut total, mut passed) = (0, None);
    for d in all {
        total += day_reviews[&d];
        if passed.is_none() && total >= FOX_REVIEWS {
            passed = Some(d);
        }
    }
    let first_pond = trees.iter().find(|t| t.get("gap").is_some()).map(ago);
    let birthday = trees.first().map_or(-1, |t| ago(t) - CABIN_AGE_DAYS);
    let found = |key: &str| -> Option<i64> {
        match key {
            "deer" => streak_at.get(&DEER_STREAK).copied(),
            "stag" => streak_at.get(&STAG_STREAK).copied(),
            "bear" => streak_at.get(&BEAR_STREAK).copied(),
            "rabbit" => trees.get(RABBIT_TREES as usize - 1).map(ago),
            "fox" => passed,
            "heron" => first_pond,
            "cabin" => (birthday >= 0).then_some(birthday),
            _ => None,
        }
    };
    visitors
        .iter()
        .filter_map(|v| {
            let key = v["key"].as_str()?;
            let d = found(key).or_else(|| v["day"].as_i64().map(|day| today - day))?;
            (d >= 0).then(|| json!({ "key": key, "ago": d }))
        })
        .collect()
}

/// Whether a tree turned ancient today: remembered in `memory`, so a tree is
/// news once, and the first look takes in the ancient trees already there
/// (payload._new_ancient_today, for the whole forest and no start date).
fn new_ancient_today(memory: &mut Value, trees: &[Tree], today: NaiveDate, start: Option<&str>) -> bool {
    let today_iso = iso(today);
    // (remembered for each start date, as the animals are: a forest begun on another day takes in
    // the ancient trees it has without a word)
    let key = start.map_or_else(|| "all".to_string(), |s| format!("from {s}"));
    let mut days: Vec<i64> =
        trees.iter().filter(|t| t["stage"].as_i64() == Some(ANCIENT)).filter_map(|t| t["day"].as_i64()).collect();
    days.sort();
    let ints = |v: Option<&Value>| -> Option<Vec<i64>> {
        v.and_then(Value::as_array).map(|a| a.iter().filter_map(Value::as_i64).collect())
    };
    let every: Map<String, Value> = memory.get("ancient").and_then(|v| v.as_object().cloned()).unwrap_or_default();
    let legacy = if key == "all" { ints(memory.get("ancient_days")) } else { None };
    let known = ints(every.get(&key)).or(legacy);
    let mut event = memory.get("ancient_event").and_then(Value::as_str) == Some(today_iso.as_str());
    let turned: Vec<i64> = match &known {
        None => vec![],
        Some(k) => days.iter().filter(|d| !k.contains(d)).copied().collect(),
    };
    if known.is_none() || !turned.is_empty() {
        let mut turned: HashSet<i64> = turned.into_iter().collect();
        if !turned.is_empty() {
            if event {
                turned.extend(ints(memory.get("ancient_event_days")).unwrap_or_default());
            }
            let mut sorted: Vec<i64> = turned.iter().copied().collect();
            sorted.sort();
            memory["ancient_event"] = json!(today_iso);
            memory["ancient_event_days"] = json!(sorted);
            event = true;
        }
        let mut every_out = Map::new();
        for (k, v) in &every {
            if let Some(list) = ints(Some(v)) {
                let mut all: Vec<i64> = list.into_iter().chain(turned.iter().copied()).collect();
                all.sort();
                all.dedup();
                every_out.insert(k.clone(), json!(all));
            }
        }
        let mut all: Vec<i64> = days.iter().copied().chain(known.unwrap_or_default()).collect();
        all.sort();
        all.dedup();
        every_out.insert(key, json!(all));
        memory["ancient"] = Value::Object(every_out);
        if let Some(m) = memory.as_object_mut() {
            m.remove("ancient_days");
        }
    }
    let shown = ints(memory.get("ancient_event_days")).unwrap_or_default();
    event && shown.iter().any(|d| days.contains(d))
}

/// Indexes of trees planted on this calendar day in an earlier year (29 Feb
/// on 28 Feb in years without one).
fn anniversaries(trees: &[Tree], on: NaiveDate) -> Vec<usize> {
    let leapless = on.month() == 2 && on.day() == 28 && NaiveDate::from_ymd_opt(on.year(), 2, 29).is_none();
    trees
        .iter()
        .enumerate()
        .filter_map(|(i, t)| {
            let d = NaiveDate::parse_from_str(t["date"].as_str()?, "%Y-%m-%d").ok()?;
            let same = (d.month(), d.day()) == (on.month(), on.day());
            let leap = leapless && (d.month(), d.day()) == (2, 29);
            (d.year() < on.year() && (same || leap)).then_some(i)
        })
        .collect()
}

// ---------- the scene (scene.py) ----------

/// A deterministic 0..1 value for a date, so choices hold all day.
fn roll(date: NaiveDate, salt: &str) -> f64 {
    let digest = Sha1::digest(format!("{}|{salt}", date.format("%Y-%m-%d")).as_bytes());
    u32::from_be_bytes([digest[0], digest[1], digest[2], digest[3]]) as f64 / 4_294_967_296.0
}

fn moon_phase(now: f64) -> f64 {
    let days = (now - KNOWN_NEW_MOON as f64) / DAY_SECS as f64;
    (days / SYNODIC_MONTH).rem_euclid(1.0)
}

/// The time of day at `now`: by the place's sunrise and sunset (instants), or
/// without them by the default ones on the local clock (scene.time_of_day).
fn time_of_day(now: f64, sun: Option<(DateTime<Utc>, DateTime<Utc>)>) -> &'static str {
    let t = DateTime::<Utc>::from_timestamp(now as i64, 0).unwrap_or_default();
    let (rise, set) = sun.unwrap_or_else(|| {
        let local = local(now as i64);
        let at = |h: u32, m: u32| {
            local
                .date_naive()
                .and_hms_opt(h, m, 0)
                .and_then(|d| chrono::Local.from_local_datetime(&d).single())
                .map_or(t, |d| d.with_timezone(&Utc))
        };
        (at(DEFAULT_SUNRISE.0, DEFAULT_SUNRISE.1), at(DEFAULT_SUNSET.0, DEFAULT_SUNSET.1))
    });
    let tw = chrono::Duration::minutes(TWILIGHT_MINUTES);
    if rise - tw <= t && t < rise + tw {
        "dawn"
    } else if set - tw <= t && t < set + tw {
        "dusk"
    } else if set - tw * 2 <= t && t < set - tw {
        "golden_hour"
    } else if rise + tw <= t && t < set - tw {
        "day"
    } else {
        "night"
    }
}

/// The five look settings for this moment (scene.choose_mood): the preset's,
/// or with the real sky on, the live weather (the preset's own without it)
/// and the time of day by the clock.
pub fn mood(look: &Look, now_ts: f64) -> Value {
    let now = local(now_ts as i64);
    let date = now.date_naive();
    let rolled = |weather: &str| matches!(weather, "cloudy" | "rain" | "storm") && roll(date, "wind") < WIND_CHANCE;
    let instant = |v: &Value| DateTime::parse_from_rfc3339(v.as_str()?).ok().map(|t| t.with_timezone(&Utc));
    let real = look.live.as_ref().filter(|_| look.real_sky);
    let (weather, source, windy) = match real {
        Some(r) => (r["weather"].as_str().unwrap_or("cloudy").to_string(), "real", r["windy"].as_bool().unwrap_or(false)),
        None => (look.weather.clone(), if look.real_sky { "preset" } else { "manual" }, rolled(&look.weather)),
    };
    let time = if !look.real_sky {
        look.time.clone()
    } else if let Some(polar) = real.and_then(|r| r["polar"].as_str()) {
        (if polar == "day" { "day" } else { "night" }).to_string()
    } else {
        // (the sun's times are for the day the weather was read: moved by whole days onto today's)
        let sun = real.and_then(|r| Some((instant(&r["sunrise"])?, instant(&r["sunset"])?))).map(|(rise, set)| {
            let noon = rise + (set - rise) / 2;
            let days = round_even((now_ts - noon.timestamp_millis() as f64 / 1000.0) / DAY_SECS as f64);
            let moved = chrono::Duration::days(days);
            (rise + moved, set + moved)
        });
        time_of_day(now_ts, sun).to_string()
    };
    let mut mood = json!({
        "time": time,
        "home": look.time,
        "clock": look.real_sky,
        "weather": weather,
        "special": look.environment,
        "wind": windy,
        "environment": look.environment,
        "landscape": look.landscape,
        "landmark": look.landmark,
        "moon": round_to(moon_phase(now_ts), 3),
        "source": source,
    });
    if let Some(r) = real {
        mood["temp"] = r["temp"].clone();
        mood["city"] = json!(look.city);
    }
    mood
}

// ---------- the journal (journal.py, events_state.news_line) ----------

// Counts worth remarking on, on the day they are reached.
const TREE_MILESTONES: [i64; 10] = [1, 10, 25, 50, 100, 250, 500, 1000, 2000, 5000];
const STREAK_MILESTONES: [i64; 9] = [7, 30, 50, 100, 200, 365, 500, 730, 1000];
// The journal's line on the day each animal comes (milestones.ARRIVED).
const ARRIVED: [(&str, &str); 10] = [
    ("rabbit", "visitor.a_rabbit_wandered_in_your_forest"),
    ("deer", "visitor.a_deer_wandered_in_you_kept"),
    ("fox", "visitor.a_fox_wandered_in_you_passed"),
    ("owl", "visitor.an_owl_wandered_in_your_first"),
    ("heron", "visitor.a_heron_wandered_in_a_pond"),
    ("stag", "visitor.a_stag_wandered_in_you_kept"),
    ("cabin", "visitor.a_little_cabin_now_stands_at"),
    ("bear", "visitor.a_bear_wandered_in_you_kept"),
    ("squirrel", "visitor.a_family_of_squirrels_wandered_in"),
    ("eagle", "visitor.an_eagle_wandered_in_you_knew"),
];

/// A line of the add-on's, by its id, for the page to write in its
/// language: `n` for a plural, `values` its placeholders (those in `dates`
/// are ISO dates, to write as dates).
fn line(id: &str, n: Option<i64>, values: Value) -> Value {
    json!({ "id": id, "n": n, "values": values })
}

/// What the events brought today, if anything: an asteroid's strike, a fire,
/// or a backlog cleared (events_state.news_line).
fn news_line(extras: &Map<String, Value>, backlog: &Map<String, Value>) -> Option<Value> {
    let strike = &extras["strike"];
    if strike["news"] == true && strike["told"] == true {
        let lost = strike["lost"].as_i64().unwrap_or(0);
        return Some(line("events.an_asteroid_took_your_forest_of", Some(lost), json!({ "trees": lost })));
    }
    let fire = &extras["fire"];
    if fire.is_object() {
        if fire["smoke"].as_i64().unwrap_or(0) > 0 {
            let missed = fire["from"].as_i64().unwrap_or(FIRE_FROM) - 1;
            // (the fire breaks out after a single day: smoke before today's study)
            return Some(if missed == 0 {
                line("events.smoke_is_rising_from_your_forest_study", None, json!({}))
            } else {
                line("events.smoke_is_rising_from_your_forest_n", Some(missed), json!({}))
            });
        }
        if fire["out"] == true {
            return Some(line("events.the_last_of_the_fire_is", None, json!({})));
        }
        if fire["news"] == true {
            let n = fire["trees"].as_i64().unwrap_or(0);
            let days = fire["heal"].as_i64().unwrap_or(FIRE_HEAL_DAYS);
            return Some(line("events.a_fire_broke_out_while_you", Some(n), json!({ "trees": n, "days": days })));
        }
    }
    // (blown away only with tumbleweeds to blow: else it is said plainly, events_state.keep_calm)
    if backlog["cleared"] == true {
        return Some(line("events.you_cleared_your_overdue_reviews_the", None, json!({})));
    }
    if extras.get("cleared_quietly") == Some(&json!(true)) {
        return Some(line("events.you_cleared_your_overdue_reviews", None, json!({})));
    }
    None
}

/// The one line under the forest, on the days there is something to say
/// (journal.journal): an animal arrived, a tree turned ancient, an
/// anniversary came round, a milestone was passed, or the grass stands tall.
/// `starry`: a clear night, when the night sky's events show.
#[allow(clippy::too_many_arguments)]
fn journal(stats: &Map<String, Value>, visitors: &[Value], events: &[&str], trees: &[Tree], anniversaries: &[usize],
           stagnation: f64, today: NaiveDate, starry: bool) -> Option<Value> {
    if trees.is_empty() {
        return Some(line("journal.study_some_new_cards_and_your", None, json!({})));
    }
    for v in visitors {
        if v["new"] == true {
            if let Some((_, id)) = ARRIVED.iter().find(|(k, _)| v["key"] == *k) {
                return Some(line(id, None, json!({})));
            }
        }
    }
    if events.contains(&"harvest_moon") && starry {
        return Some(line("journal.a_harvest_moon_rises_over_your", None, json!({})));
    }
    if events.contains(&"meteor_shower") && starry {
        return Some(line("journal.meteors_are_falling_tonight", None, json!({})));
    }
    if events.contains(&"new_ancient") {
        let id = if starry { "journal.one_of_your_trees_became_ancient_2" } else { "journal.one_of_your_trees_became_ancient" };
        return Some(line(id, None, json!({})));
    }
    if let Some(&i) = anniversaries.first() {
        let date = trees[i]["date"].as_str().unwrap_or("");
        let years = today.year() as i64 - date.get(..4).and_then(|y| y.parse::<i64>().ok()).unwrap_or(today.year() as i64);
        let values = json!({ "date": date, "dates": ["date"] });
        return Some(if years == 1 {
            line("journal.the_tree_you_planted_on_date_2", None, values)
        } else {
            line("journal.the_tree_you_planted_on_date", Some(years), values)
        });
    }
    let int = |k: &str| stats.get(k).and_then(Value::as_i64).unwrap_or(0);
    if stats.get("planted_today") == Some(&json!(true)) {
        let (count, cards, streak) = (int("trees"), int("today_cards"), int("streak"));
        if TREE_MILESTONES.contains(&count) {
            return Some(if count == 1 {
                line("journal.your_first_tree_it_holds_n", Some(cards), json!({ "cards": cards }))
            } else {
                line("journal.your_count_th_tree_planted_today", Some(cards), json!({ "count": count, "cards": cards }))
            });
        }
        if STREAK_MILESTONES.contains(&streak) {
            return Some(line("journal.days_days_in_a_row_the", Some(streak), json!({ "days": streak })));
        }
    }
    if stagnation > 0.0 {
        // (under a week, its days: Customize lets the grass grow after 3)
        let days = trees.last().map_or(0, ago);
        if days < 7 {
            return Some(line("journal.the_grass_is_growing_tall_no_new_cards_days", Some(days), json!({})));
        }
        let weeks = days / 7;
        return Some(if weeks < 2 {
            line("journal.the_grass_is_growing_tall_no_2", None, json!({}))
        } else {
            line("journal.the_grass_is_growing_tall_no", Some(weeks), json!({}))
        });
    }
    None
}

/// Night-sky events tied to your study (they only show on clear nights).
fn scene_events(stats: &Map<String, Value>, today: NaiveDate) -> Vec<&'static str> {
    let mut out = Vec::new();
    let streak = stats.get("streak").and_then(Value::as_i64).unwrap_or(0);
    if METEOR_SHOWER_STREAKS.contains(&streak) || (today.month(), today.day()) == PERSEIDS {
        out.push("meteor_shower");
    }
    let age = stats.get("forest_age").and_then(Value::as_i64).unwrap_or(0);
    if age > 0 && age % DAYS_PER_YEAR == 0 {
        out.push("harvest_moon");
    }
    out
}

// ---------- the year's recap (recap.py) and the days it keeps (year_log.py) ----------

// offered from Dec 1 (the year so far) through Jan 15
const RECAP_WINDOW_TO: u32 = 15;
// fewer days studied than this: the short version, the title and the summary alone
const RECAP_SHORT_UNDER: usize = 7;
// what the milestones bring that isn't an animal: never among the year's animals
const NOT_ANIMALS: [&str; 3] = ["cabin", "birdhouse", "mushrooms"];
// a deck smaller than this, its last new card learned, isn't one to look back on
const FINISHED_LEAST_CARDS: i64 = 20;
const RECAP_EARLY: &str = ":early";

/// The year whose recap is offered on `day`: Y from Dec 1 of Y through Jan 15 of Y+1.
fn recap_year_for(day: NaiveDate) -> Option<i32> {
    match day.month() {
        12 => Some(day.year()),
        1 if day.day() <= RECAP_WINDOW_TO => Some(day.year() - 1),
        _ => None,
    }
}

fn days_between(a: NaiveDate, b: NaiveDate) -> i64 {
    (b - a).num_days()
}

/// The streaks between `first` and `last`, as the heatmap counts them: (days studied, first day,
/// last day). A day in `skip` neither breaks a streak nor adds to it (recap.runs).
fn recap_runs(studied: &HashSet<NaiveDate>, skip: &HashSet<NaiveDate>, first: NaiveDate, last: NaiveDate)
              -> Vec<(i64, NaiveDate, NaiveDate)> {
    let (mut out, mut cur): (Vec<(i64, NaiveDate, NaiveDate)>, Option<(i64, NaiveDate, NaiveDate)>) = (vec![], None);
    let mut d = first;
    while d <= last {
        if studied.contains(&d) {
            cur = Some(cur.map_or((1, d, d), |c| (c.0 + 1, c.1, d)));
        } else if !skip.contains(&d) {
            out.extend(cur.take());
        }
        d = d.succ_opt().unwrap();
    }
    out.extend(cur);
    out
}

/// A warm word for the year's rhythm, never its size: the first rule that fits (recap.label).
fn recap_label(year: i32, studied: &[NaiveDate], last: NaiveDate, first_ever: Option<NaiveDate>,
               streak: Option<(i64, NaiveDate, NaiveDate)>, skip: &HashSet<NaiveDate>, off: &HashSet<NaiveDate>) -> Value {
    if studied.is_empty() {
        return json!({ "key": "quiet" });
    }
    // away two weeks or more (days a streak passes over not counted), then back nine days in ten
    let away: Vec<(NaiveDate, NaiveDate)> = studied
        .windows(2)
        .filter_map(|w| {
            let gap = days_between(w[0], w[1]) - 1;
            let passed = (1..=gap).filter(|k| skip.contains(&(w[0] + chrono::Duration::days(*k)))).count() as i64;
            (gap > 0 && gap - passed >= 14).then_some((w[0], w[1]))
        })
        .collect();
    if let (Some(&(_, back)), Some(s)) = (away.last(), streak) {
        if s.0 >= 30 && s.2 >= last - chrono::Duration::days(1) {
            let span = days_between(back, last) + 1;
            if studied.iter().filter(|d| **d >= back).count() as f64 >= 0.9 * span as f64 {
                return json!({ "key": "comeback", "month": back.month0() });
            }
        }
    }
    if let Some(first) = first_ever.filter(|f| f.year() == year && days_between(*f, last) < 90) {
        return json!({ "key": "new", "date": iso(first), "days": studied.len() });
    }
    let n = studied.len();
    let seen: HashSet<NaiveDate> = studied.iter().copied().collect();
    let span = days_between(studied[0], last) + 1
        - off.iter().filter(|d| **d >= studied[0] && **d <= last && !seen.contains(d)).count() as i64;
    if n >= 7 && n as f64 >= 0.8 * span as f64 {
        return json!({ "key": "steady" });
    }
    let mut by_weekday = [0usize; 7];
    for d in studied {
        by_weekday[d.weekday().num_days_from_monday() as usize] += 1;
    }
    by_weekday.sort();
    if n >= 12 && (by_weekday[4] + by_weekday[5] + by_weekday[6]) as f64 >= 0.85 * n as f64 {
        return json!({ "key": "weekly" });
    }
    let mut by_month = [0usize; 12];
    for d in studied {
        by_month[d.month0() as usize] += 1;
    }
    // (the first of the busiest months, as Python's max)
    let top = (0..12).fold(0, |best, m| if by_month[m] > by_month[best] { m } else { best });
    if by_month[top] >= 7 && by_month[top] as f64 >= n as f64 / 3.0 {
        return json!({ "key": "season", "month": top, "days": by_month[top] });
    }
    json!({ "key": if n >= 3 { "patient" } else { "quiet" } })
}

/// The year in numbers, from its days up to `last` (recap.numbers).
#[allow(clippy::too_many_arguments)]
fn recap_numbers(year: i32, reviews: &BTreeMap<NaiveDate, i64>, seconds: &BTreeMap<NaiveDate, i64>, trees: &[Tree],
                 skip: &HashSet<NaiveDate>, last: NaiveDate, animals: &[(String, NaiveDate)], off: &HashSet<NaiveDate>)
                 -> Map<String, Value> {
    let start = NaiveDate::from_ymd_opt(year, 1, 1).unwrap();
    let end = NaiveDate::from_ymd_opt(year, 12, 31).unwrap().min(last);
    let days: BTreeMap<NaiveDate, i64> = reviews.range(start..=end).filter(|(_, n)| **n > 0).map(|(d, n)| (*d, *n)).collect();
    let studied: Vec<NaiveDate> = days.keys().copied().collect();
    let (from, to) = (iso(start), iso(end));
    let grown: Vec<&Tree> = trees
        .iter()
        .filter(|t| t["date"].as_str().is_some_and(|d| d >= from.as_str() && d <= to.as_str()))
        .collect();
    let (mut months, mut month_days) = ([0i64; 12], [0i64; 12]);
    for (d, n) in &days {
        months[d.month0() as usize] += n;
        month_days[d.month0() as usize] += 1;
    }
    // (the busiest, the earliest of those)
    let best_day = days.iter().fold(None, |best: Option<(NaiveDate, i64)>, (d, n)| match best {
        Some(b) if b.1 >= *n => Some(b),
        _ => Some((*d, *n)),
    });
    let best_month = (!studied.is_empty()).then(|| (0..12).fold(0, |b, m| if months[m] > months[b] { m } else { b }));
    let studied_set: HashSet<NaiveDate> = studied.iter().copied().collect();
    let streaks = if studied.is_empty() { vec![] } else { recap_runs(&studied_set, skip, start, end) };
    let best = streaks.iter().fold(None, |b: Option<(i64, NaiveDate, NaiveDate)>, r| match b {
        Some(b) if b.0 >= r.0 => Some(b),
        _ => Some(*r),
    });
    let first_ever = reviews.iter().find(|(_, n)| **n > 0).map(|(d, _)| *d);
    let mut animals: Vec<&(String, NaiveDate)> = animals
        .iter()
        .filter(|(k, d)| *d >= start && *d <= end && !NOT_ANIMALS.contains(&k.as_str()))
        .collect();
    animals.sort_by(|a, b| (a.1, &a.0).cmp(&(b.1, &b.0)));
    let mut out = Map::new();
    out.insert("year".into(), json!(year));
    out.insert("last".into(), json!(iso(end)));
    out.insert("first".into(), json!(studied.first().map(|d| iso(*d))));
    out.insert("studied".into(), json!(studied.len()));
    out.insert("reviews".into(), json!(days.values().sum::<i64>()));
    out.insert("seconds".into(), json!(seconds.range(start..=end).map(|(_, s)| s).sum::<i64>()));
    out.insert("newCards".into(), json!(grown.iter().map(|t| t["n"].as_i64().unwrap_or(0)).sum::<i64>()));
    out.insert("trees".into(), json!(grown.len()));
    out.insert("bestDay".into(), json!(best_day.map(|(d, n)| json!([iso(d), n]))));
    out.insert("bestMonth".into(), json!(best_month.map(|m| json!([m, months[m], month_days[m]]))));
    out.insert("bestStreak".into(), json!(best.map(|b| json!([b.0, iso(b.1), iso(b.2)]))));
    out.insert("months".into(), json!(months));
    out.insert("short".into(), json!(studied.len() < RECAP_SHORT_UNDER));
    out.insert("label".into(), recap_label(year, &studied, end, first_ever, streaks.last().copied(), skip, off));
    out.insert("animals".into(), json!(animals.iter().map(|(k, d)| json!({ "key": k, "date": iso(*d) })).collect::<Vec<_>>()));
    out
}

/// The decks whose every card was learned in `year` (recap.finished): `rows` (deck id, cards, new
/// cards left, the newest first answer as a revlog id) from load_deck_firsts, `names` each normal
/// deck's, `excluded` the decks left out. A deck counts with its subdecks; one whose parent is
/// finished too is said once, as the parent. Oldest first.
fn recap_finished(rows: &[(i64, i64, i64, Option<i64>)], names: &[(i64, String)], year: i32,
                  date_of_ms: &dyn Fn(i64) -> NaiveDate, excluded: &HashSet<i64>) -> Vec<Value> {
    // name -> [cards, new cards left, the newest first answer, a subdeck left out]
    let mut whole: HashMap<String, (i64, i64, Option<i64>, bool)> = HashMap::new();
    let prefixes = |name: &str| -> Vec<String> {
        let parts: Vec<&str> = name.split("::").collect();
        (1..=parts.len()).map(|k| parts[..k].join("::")).collect()
    };
    for (did, name) in names {
        for p in prefixes(name) {
            let w = whole.entry(p).or_insert((0, 0, None, false));
            if excluded.contains(did) {
                w.3 = true;
            }
        }
    }
    let name_of: HashMap<i64, &String> = names.iter().map(|(d, n)| (*d, n)).collect();
    let own: HashMap<i64, (i64, i64, Option<i64>)> = rows.iter().map(|r| (r.0, (r.1, r.2, r.3))).collect();
    for (did, (n, left, last)) in &own {
        let Some(name) = name_of.get(did) else { continue };
        for p in prefixes(name) {
            let w = whole.get_mut(&p).unwrap();
            w.0 += n;
            w.1 += left;
            if let Some(l) = last.filter(|l| w.2.is_none_or(|b| *l > b)) {
                w.2 = Some(l);
            }
        }
    }
    let done: HashMap<&String, NaiveDate> =
        whole.iter().filter(|(_, w)| w.0 > 0 && w.1 == 0 && w.2.is_some()).map(|(n, w)| (n, date_of_ms(w.2.unwrap()))).collect();
    let ids: HashMap<&String, i64> = names.iter().map(|(d, n)| (n, *d)).collect();
    let mut kids: HashMap<String, Vec<&String>> = HashMap::new();
    for (n, w) in &whole {
        if let (Some((parent, _)), true) = (n.rsplit_once("::"), w.0 > 0) {
            kids.entry(parent.to_string()).or_default().push(n);
        }
    }
    let said_whole = |name: &String| {
        let parts = kids.get(name).map_or(&[][..], |v| &v[..]);
        let mine = ids.get(name).and_then(|d| own.get(d));
        parts.iter().all(|d| done.get(*d).is_some_and(|dd| dd.year() == year))
            && !(!parts.is_empty()
                && mine.is_some_and(|m| m.0 > 0 && !m.2.is_some_and(|l| date_of_ms(l).year() == year)))
    };
    let out: Vec<(&String, NaiveDate, i64)> = names
        .iter()
        .map(|(_, n)| n)
        .filter(|n| {
            done.get(n).is_some_and(|d| d.year() == year) && whole[*n].0 >= FINISHED_LEAST_CARDS && !whole[*n].3 && said_whole(n)
        })
        .map(|n| (n, done[n], whole[n].0))
        .collect();
    let said: HashSet<&String> = out.iter().map(|x| x.0).collect();
    let mut kept: Vec<&(&String, NaiveDate, i64)> = out
        .iter()
        .filter(|x| {
            let parts: Vec<&str> = x.0.split("::").collect();
            !(1..parts.len()).any(|k| said.contains(&parts[..k].join("::")))
        })
        .collect();
    // (each by its own name, but where two would read the same: by as much of its path as tells them apart)
    let mut tails: HashMap<String, usize> = HashMap::new();
    for x in &kept {
        let parts: Vec<&str> = x.0.split("::").collect();
        for k in 1..=parts.len() {
            *tails.entry(parts[parts.len() - k..].join("::")).or_default() += 1;
        }
    }
    let short = |n: &str| {
        let parts: Vec<&str> = n.split("::").collect();
        (1..=parts.len()).map(|k| parts[parts.len() - k..].join("::")).find(|t| tails[t] == 1).unwrap_or(n.to_string())
    };
    kept.sort_by(|a, b| (a.1, a.0).cmp(&(b.1, b.0)));
    kept.iter().map(|(n, d, c)| json!({ "name": short(n), "full": n, "date": iso(*d), "cards": c })).collect()
}

/// Each normal deck's own cards (by home deck): (deck, cards, new cards left, the newest of their
/// first answers from `since` ms on) (study_log.load_deck_firsts).
fn load_deck_firsts(col: &Collection, in_decks: &str, since: i64) -> Result<Vec<(i64, i64, i64, Option<i64>)>> {
    let firsts = format!(
        "select cid, min(id) as first from revlog r where id >= ?1 and {ANSWERED} group by cid \
         having not exists (select 1 from revlog o where o.cid = r.cid and o.id < ?1 and o.ease > 0 and o.type in (0, 1, 2, 3))"
    );
    let mut st = col.storage.db().prepare(&format!(
        "select coalesce(nullif(c.odid, 0), c.did), count(), sum(c.type = 0), max(f.first) from cards c \
         left join ({firsts}) f on f.cid = c.id where not (c.type = 0 and c.queue = -1){in_decks} group by 1"
    ))?;
    let mut rows = st.query([since])?;
    let mut out = Vec::new();
    while let Some(r) = rows.next()? {
        out.push((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?));
    }
    Ok(out)
}

/// What the deck list needs for the year's recap, or None outside its window or for a year with
/// no day studied (recap.for_page). `day_reviews` and `day_time` the heatmap's days (the whole
/// record), `own_days` the forest's own, `trees` the forest's now, `planted` as the study grew
/// them (before an asteroid took any), `free` the days a streak passes over.
#[allow(clippy::too_many_arguments)]
fn recap(col: &mut Collection, at: Moment, memory: &Value, day_reviews: &HashMap<i64, i64>, day_time: &HashMap<i64, i64>,
         own_days: &HashMap<i64, i64>, trees: &[Tree], planted: &[Tree], visitors: &[Value], free: &HashSet<i64>,
         week_start: i64, scope: &Scope) -> Result<Option<Value>> {
    let today = day_date(0, at.cutoff);
    let Some(year) = recap_year_for(today) else { return Ok(None) };
    let date_of = |ago: i64| day_date(ago, at.cutoff);
    let reviews: BTreeMap<NaiveDate, i64> = day_reviews.iter().filter(|(_, n)| **n > 0).map(|(a, n)| (date_of(*a), *n)).collect();
    if !reviews.keys().any(|d| d.year() == year) {
        return Ok(None); // (nothing studied that year: nothing to look back on)
    }
    let seconds: BTreeMap<NaiveDate, i64> = day_time.iter().map(|(a, s)| (date_of(*a), *s)).collect();
    let skip: HashSet<NaiveDate> = free.iter().map(|a| date_of(*a)).collect();
    // the animals whose milestone the history dates (recap.earned: no recorded day to fall back on)
    let bare: Vec<Value> = visitors.iter().map(|v| json!({ "key": v["key"] })).collect();
    let animals: Vec<(String, NaiveDate)> = animal_days(&bare, trees, own_days, at.today)
        .iter()
        .filter_map(|a| Some((a["key"].as_str()?.to_string(), date_of(a["ago"].as_i64()?))))
        .collect();
    let mut out = recap_numbers(year, &reviews, &seconds, planted, &skip, today, &animals, &HashSet::new());
    // the heatmap of the year, By year: its days to the year's end (or today)
    let start = NaiveDate::from_ymd_opt(year, 1, 1).unwrap();
    let last = NaiveDate::parse_from_str(out["last"].as_str().unwrap(), "%Y-%m-%d").unwrap();
    let (shift, span) = (days_between(last, today), days_between(start, last));
    let mut frees: Vec<i64> = free.iter().map(|a| a - shift).filter(|a| (0..=span).contains(a)).collect();
    frees.sort();
    out.insert("calendar".into(), json!({
        "view": "by_year", "shadeBy": "reviews", "weekStart": week_start, "start": iso(start),
        "days": (0..=span).map(|i| reviews.get(&(start + chrono::Duration::days(i))).copied().unwrap_or(0)).collect::<Vec<_>>(),
        "due": [], "planted": [], "animals": [], "ponds": [], "marks": [], "gone": [], "browse": false,
        "free": frees.iter().map(|a| json!([a, a])).collect::<Vec<_>>(), "daysOff": [],
    }));
    // the decks learned to their last card that year
    let names = col.get_all_normal_deck_names(false)?.into_iter().map(|(d, n)| (d.0, n)).collect::<Vec<_>>();
    let firsts_from = (at.cutoff - (days_between(start, today) + 1) * DAY_SECS) * 1000;
    let rows = load_deck_firsts(col, &scope.in_decks, firsts_from)?;
    let excluded: HashSet<i64> = scope.excluded.iter().copied().collect();
    let date_of_ms = |ms: i64| day_date((at.cutoff - 1 - ms / 1000).div_euclid(DAY_SECS), at.cutoff);
    out.insert("finished".into(), json!(recap_finished(&rows, &names, year, &date_of_ms, &excluded)));
    // in December the year so far; answered then, its card comes back once in January (recap.entry)
    let early = year == today.year();
    out.insert("early".into(), json!(early));
    out.insert("entry".into(), json!(recap_entry(memory, year as i64, early)));
    Ok(Some(Value::Object(out)))
}

/// How the year's recap is offered (recap.entry): as a card until its card is answered, then as a
/// link; answered in December (the year so far), the card comes back once the year is over.
pub fn recap_entry(memory: &Value, year: i64, early: bool) -> &'static str {
    let was = memory["recap"][year.to_string()].as_str().unwrap_or("");
    if was.is_empty() || (was.ends_with(RECAP_EARLY) && !early) {
        "card"
    } else {
        "link"
    }
}

/// The year's card answered: "opened" or "dismissed", in December (`early`) or once the year was
/// over; opened stays opened (recap.answer).
pub fn answer_recap(memory: &mut Value, year: i64, how: &str, early: bool) {
    if !memory.is_object() {
        *memory = json!({});
    }
    if !memory["recap"].is_object() {
        memory["recap"] = json!({});
    }
    let key = year.to_string();
    let was = memory["recap"][&key].as_str().unwrap_or("").to_string();
    if was != "opened" && !(early && was == format!("opened{RECAP_EARLY}")) {
        memory["recap"][&key] = json!(format!("{how}{}", if early { RECAP_EARLY } else { "" }));
    }
}

// the weathers kept (scene.WEATHERS)
const WEATHERS: [&str; 8] = ["clear", "cloudy", "fog", "rain", "storm", "snow", "deep_winter", "after_rain"];

/// Today's scenery, and its weather while it is the real sky's, kept for next year's recap in the
/// collection's config, one key a month, so it syncs (year_log.record). Writes only what is new.
fn record_day(col: &mut Collection, today: NaiveDate, scenery: &str, mood: &Value) -> Result<()> {
    let key = format!("memoryForestDays.{:04}-{:02}", today.year(), today.month());
    let kept: Option<Vec<u8>> = col
        .storage
        .db()
        .query_row("select val from config where key = ?1", [&key], |r| r.get(0))
        .ok();
    let mut month = kept
        .and_then(|v| serde_json::from_slice::<Value>(&v).ok())
        .filter(Value::is_object)
        .unwrap_or_else(|| json!({}));
    let day = today.day().to_string();
    let was = month.get(&day).filter(|v| v.is_object()).cloned().unwrap_or_else(|| json!({}));
    let mut seen: Vec<Value> = was["w"].as_array().cloned().unwrap_or_default();
    let weather = mood["weather"].as_str().unwrap_or("");
    if mood["source"] == "real" && WEATHERS.contains(&weather) && !seen.contains(&json!(weather)) {
        seen.push(json!(weather));
    }
    let mut now = was.clone();
    now["s"] = json!(scenery);
    if !seen.is_empty() {
        now["w"] = json!(seen);
    }
    if now == was {
        return Ok(());
    }
    month[&day] = now;
    // Pending (usn -1) without moving the collection's modification time, as set_config_json
    // would: the record isn't a change of yours waiting to sync (the sync button's dot came back
    // right after a sync, when the forest recorded the day as it ended, or when the weather
    // turned). A sync sends the whole config whenever this side has changed, so it goes with
    // your next review.
    let modified = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| d.as_secs() as i64);
    col.storage.db().execute(
        "insert or replace into config (key, usn, mtime_secs, val) values (?1, -1, ?2, ?3)",
        rusqlite::params![key, modified, serde_json::to_vec(&month)?],
    )?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn days(v: &[i64]) -> HashSet<i64> {
        v.iter().copied().collect()
    }

    /// load_free_days as it was, in SQL (a window function over the whole log): what the
    /// one-pass version must give.
    fn load_free_days_sql(col: &Collection, cutoff: i64, only: &str) -> Result<HashSet<i64>> {
        let db = col.storage.db();
        let day = format!("(({cutoff} - 1 - id / 1000) / {DAY_SECS})");
        let spans = format!(
            "select cid, {day} as d, case when ivl > 0 then {day} - ivl \
             when ivl < 0 then ({cutoff} - 1 - id / 1000 + ivl) / {DAY_SECS} end as due_on, \
             lead({day}) over (partition by cid order by id) as next from revlog not indexed \
             where id < {} and not {PREVIEW}{only}",
            cutoff * 1000
        );
        let oldest: Option<i64> = db.query_row(
            &format!("select max({day}) from revlog where id < ?1 and not {PREVIEW}{only}"),
            [cutoff * 1000],
            |r| r.get(0),
        )?;
        let Some(oldest) = oldest else { return Ok(HashSet::new()) };
        let mut studied = HashSet::new();
        {
            let mut st = db.prepare(&format!("select distinct {day} from revlog where {ANSWERED} and id < ?1{only}"))?;
            let mut rows = st.query([cutoff * 1000])?;
            while let Some(r) = rows.next()? {
                studied.insert(r.get::<_, i64>(0)?);
            }
        }
        let ranges = format!(
            "select min(due_on, {oldest}) as older, case when next is not null then next + 1 \
             when cid in (select id from cards where queue in (1, 2, 3)) then 0 else -1 end as newer from ({spans}) \
             where due_on is not null"
        );
        let mut due = vec![0i64; oldest as usize + 2];
        let mut after: Vec<i64> = studied.iter().copied().collect();
        after.sort();
        let mut st = db.prepare(&format!("select older, newer, count() from ({ranges}) where older >= max(newer, 0) group by 1, 2"))?;
        let mut rows = st.query([])?;
        while let Some(r) = rows.next()? {
            let older: i64 = r.get(0)?;
            let mut newer: i64 = r.get(1)?;
            let n: i64 = r.get(2)?;
            if newer < 0 {
                let at = after.partition_point(|&d| d <= older);
                newer = if at > 0 { after[at - 1] + 1 } else { 0 };
                if newer > older {
                    continue;
                }
            }
            due[newer as usize] += n;
            due[older as usize + 1] -= n;
        }
        let mut free = HashSet::new();
        let mut level = 0;
        for d in 0..=oldest {
            level += due[d as usize];
            if !studied.contains(&d) && level <= 0 {
                free.insert(d);
            }
        }
        Ok(free)
    }

    /// The recap's entry as the deck list's kept page is updated with when the card is answered
    /// (api.rs forest_recap), rather than the forest worked out again: recap.entry's rules.
    #[test]
    fn recap_entry_follows_the_answer() {
        let mut memory = json!({});
        // not answered: a card, in December and in January
        assert_eq!(recap_entry(&memory, 2026, true), "card");
        assert_eq!(recap_entry(&memory, 2026, false), "card");
        // dismissed in December: a link for the rest of it, the card once more in January
        answer_recap(&mut memory, 2026, "dismissed", true);
        assert_eq!(recap_entry(&memory, 2026, true), "link");
        assert_eq!(recap_entry(&memory, 2026, false), "card");
        // answered in January: a link from then on; other years untouched
        answer_recap(&mut memory, 2026, "dismissed", false);
        assert_eq!(recap_entry(&memory, 2026, false), "link");
        assert_eq!(recap_entry(&memory, 2027, true), "card");
        // opened stays opened (a later dismissal doesn't undo it)
        let mut memory = json!({});
        answer_recap(&mut memory, 2026, "opened", false);
        answer_recap(&mut memory, 2026, "dismissed", false);
        assert_eq!(memory["recap"]["2026"], "opened");
        assert_eq!(recap_entry(&memory, 2026, false), "link");
    }

    /// The one-pass free days are the SQL version's, on a log with every kind of entry
    /// (previews, unanswered, manual), intervals in seconds, none and in days, cards still
    /// due and done with, a deck left out, and cutoffs in the past (later entries not seen).
    #[test]
    fn free_days_in_one_pass_match_the_sql() {
        let dir = tempfile::tempdir().unwrap();
        let mut col = anki::collection::CollectionBuilder::new(dir.path().join("collection.anki2")).build().unwrap();
        let basic = col.get_notetype_by_name("Basic").unwrap().unwrap();
        let mut cards = Vec::new();
        for (deck, n) in [("Kept", 60), ("Left out", 20)] {
            let did = col.get_or_create_normal_deck(deck).unwrap().id;
            for i in 0..n {
                let mut note = basic.new_note();
                note.set_field(0, format!("{deck} {i}")).unwrap();
                col.add_note(&mut note, did).unwrap();
            }
        }
        let left_out = col.get_deck_id("Left out").unwrap().unwrap();
        {
            let db = col.storage.db();
            let mut st = db.prepare("select id from cards order by id").unwrap();
            let mut rows = st.query([]).unwrap();
            while let Some(r) = rows.next().unwrap() {
                cards.push(r.get::<_, i64>(0).unwrap());
            }
        }
        let cutoff = col.timing_today().unwrap().next_day_at.0;
        let only = format!(" and cid not in (select id from cards c where coalesce(nullif(c.odid, 0), c.did) in ({}))", left_out.0);
        let compare = |col: &Collection| -> usize {
            let mut checked = 0;
            for back in [0, 1, 40, 150, 299, 400] {
                let at = cutoff - back * DAY_SECS;
                for filter in ["", only.as_str()] {
                    let mut a: Vec<_> = load_free_days(col, at, filter).unwrap().into_iter().collect();
                    let mut b: Vec<_> = load_free_days_sql(col, at, filter).unwrap().into_iter().collect();
                    a.sort();
                    b.sort();
                    assert_eq!(a, b, "{back} days back, filter {filter:?}");
                    checked += b.len();
                }
            }
            checked
        };
        // First a history with free days in it: one card studied 250 days ago, due again 100
        // days later and studied that day, then not for months (due in the future); another
        // studied 240 days ago, due 5 days later and studied 10 days later (overdue between).
        {
            let db = col.storage.db();
            let at = |ago: i64| (cutoff - ago * DAY_SECS - 3600) * 1000;
            for (id, cid, ivl) in [(at(250), cards[0], 100), (at(150), cards[0], 200), (at(240), cards[1], 5), (at(230), cards[1], 9)] {
                db.execute(
                    "insert into revlog (id, cid, usn, ease, ivl, lastIvl, factor, time, type) values (?1, ?2, 0, 3, ?3, 1, 2500, 5000, 1)",
                    [id, cid, ivl],
                )
                .unwrap();
            }
            db.execute("update cards set queue = 2 where id = ?1", [cards[0]]).unwrap();
        }
        let free = load_free_days_sql(&col, cutoff, "").unwrap();
        // Studied 250, 240, 230 and 150 days ago. Due: card 2 from 235 to 231 days ago (studied
        // at 230), and again from 221 days ago until the next day studied (150; it is new now,
        // so not due today). Card 1 is due in the future. Free: the rest, today included.
        let expected: HashSet<i64> = (0..150).chain(222..230).chain(236..240).chain(241..250).collect();
        assert_eq!(free, expected);
        assert!(compare(&col) > 500);

        // Then a busy, varied log on top.
        let mut seed: u64 = 7;
        let mut rand = |n: u64| {
            seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            (seed >> 33) % n
        };
        {
            let db = col.storage.db();
            // some cards in learning or review (still due), some suspended or new
            for &cid in &cards {
                let queue = [0, 1, 2, 3, -1, 2][rand(6) as usize];
                db.execute("update cards set queue = ?1 where id = ?2", [queue, cid]).unwrap();
            }
            let mut used = HashSet::new();
            for _ in 0..1500 {
                let cid = cards[rand(cards.len() as u64) as usize] as i64;
                let ago_secs = rand(300 * 86_400) as i64 - 86_400; // a day in the future too
                // two long breaks: days with nothing studied (and, as cards come due, some free)
                if (60..120).contains(&(ago_secs / 86_400)) || (180..260).contains(&(ago_secs / 86_400)) {
                    continue;
                }
                let mut id = (cutoff - ago_secs) * 1000 + rand(1000) as i64;
                while !used.insert(id) {
                    id += 1;
                }
                let ivl = [-600, -60, 0, 1, 2, 3, 7, 10, 30, 90, 200][rand(11) as usize];
                let kind = rand(6) as i64;
                let ease = rand(5) as i64;
                let last_ivl = [-600, 0, 1, 5, 30][rand(5) as usize];
                let factor = [0, 2500][rand(2) as usize];
                db.execute(
                    "insert into revlog (id, cid, usn, ease, ivl, lastIvl, factor, time, type) values (?1, ?2, 0, ?3, ?4, ?5, ?6, 5000, ?7)",
                    [id, cid, ease, ivl, last_ivl, factor, kind],
                )
                .unwrap();
            }
        }
        compare(&col);
    }

    #[test]
    fn streaks_pass_over_today_and_free_days() {
        // today not studied yet: yesterday's streak still stands
        assert_eq!(streaks(&days(&[1, 2, 3, 7]), &HashSet::new()), (3, 3));
        // a free day (nothing due) neither breaks nor grows it
        assert_eq!(streaks(&days(&[0, 1, 3]), &days(&[2])), (3, 3));
        assert_eq!(streaks(&HashSet::new(), &HashSet::new()), (0, 0));
    }

    #[test]
    fn breaks_and_ponds() {
        // away from day 20 to day 11 (10 days), back on day 10
        let review: HashSet<i64> = (0..=10).chain(21..=30).collect();
        assert_eq!(breaks(&review, 30), vec![(10, 10)]);
    }

    #[test]
    fn stages_and_health() {
        assert_eq!(stage_of(&[400.0, 380.0, 10.0], 0.0, false), ANCIENT);
        assert_eq!(stage_of(&[30.0], 0.0, false), MATURE);
        assert_eq!(stage_of(&[30.0], 0.6, false), SAPLING);
        assert_eq!(stage_of(&[30.0], 0.0, true), SEEDLING);
        assert_eq!(health_of(0.3), 2);
        assert_eq!(median(&[1.0, 3.0, 2.0, 10.0]), 2.5);
    }

    #[test]
    fn rounding_and_seeds_match_python() {
        assert_eq!(round_to(0.8125, 3), 0.812); // Python: round(0.8125, 3) == 0.812
        assert_eq!(round_to(2.25, 1), 2.2);
        assert_eq!(round_to(870.55, 1), 870.5); // 870.549999...
        assert_eq!(round_to(0.125, 2), 0.12);
        // hashlib.sha1(b"anki-forest-100").digest()[:4], big-endian, & 0x7FFFFFFF
        assert_eq!(seed(100), {
            let d = Sha1::digest(b"anki-forest-100");
            (u32::from_be_bytes([d[0], d[1], d[2], d[3]]) & 0x7FFF_FFFF) as i64
        });
    }

    #[test]
    fn fire_helpers_match_python() {
        assert_eq!(crc32(b"hello"), 907060870); // zlib.crc32(b"hello")
        assert_eq!(round_even(2.5), 2); // round(2.5)
        assert_eq!(round_even(3.5), 4);
        assert_eq!(round_even(0.4), 0);
    }

    #[test]
    fn strikes_and_fire() {
        // studied until 6 days ago, away 5 to 3 days ago, back since: one strike, at 5
        let review: HashSet<i64> = [0, 1, 2, 6, 7, 8].into_iter().collect();
        assert_eq!(strikes(&review, 1), vec![5]);
        // Customize: on the third day missed, so 3 days ago; none for a run of four
        assert_eq!(strikes(&review, 3), vec![3]);
        assert_eq!(strikes(&review, 4), Vec::<i64>::new());
        // three days away: a fire, healing for the 3 days studied since
        let fire = fire_state(&review, FIRE_FROM, FIRE_HEAL_DAYS).unwrap();
        assert_eq!((fire.share, fire.healed, fire.missed, fire.began), (FIRE_PER_DAY, 3, 3, Some(5)));
        // ... out after 3 days of study, when Customize says so (today the day it went out)
        assert!(fire_state(&review, FIRE_FROM, 3).unwrap().out);
        // two days missed, today not studied yet: smoke, no fire
        let smoke: HashSet<i64> = [3, 4, 5].into_iter().collect();
        assert!(fire_state(&smoke, FIRE_FROM, FIRE_HEAL_DAYS).is_none());
        assert_eq!(missed_now(&smoke), 3);
        // the asteroid on its way: two days of a grace of three missed (today counted)
        let doom = merciless(&[], &[2, 3].into_iter().collect(), &HashSet::new(), 3).doom.unwrap();
        assert_eq!(doom, json!({ "missed": 2, "grace": 3, "left": 1 }));
    }

    #[test]
    fn customize_rules() {
        let r = Rules::of("wild", &json!({ "crows": false, "fire_from": 2, "strike_after": 5, "grass_after": 99 }));
        // (Merciless's strikes are no use on Wild, and 99 days is out of range)
        assert_eq!(r, Rules { crows: false, fire_from: 2, ..Rules::own("wild") });
        assert_eq!(r.custom("wild"), json!({ "crows": false, "fire_from": 2 }));
        assert_eq!(Rules::of("peaceful", &json!({ "fire_heal": 3, "grass": true })).grass, true);
        assert_eq!(Rules::of("merciless", &json!({ "strike_after": 2.5 })).strike_after, 1);
    }

    /// The day's record waits for the next sync without being a change of its own: right after a
    /// sync, the collection still has nothing to sync.
    #[test]
    fn day_record_is_pending_but_not_a_change() {
        use anki_proto::sync::sync_status_response::Required;
        let dir = tempfile::tempdir().unwrap();
        let mut col = anki::collection::CollectionBuilder::new(dir.path().join("collection.anki2")).build().unwrap();
        col.storage.db().execute("update col set ls = max(mod, scm)", []).unwrap();
        assert_eq!(col.sync_status_offline().unwrap(), Required::NoChanges);

        let day = NaiveDate::from_ymd_opt(2026, 12, 12).unwrap();
        record_day(&mut col, day, "meadow", &json!({ "source": "real", "weather": "rain" })).unwrap();
        record_day(&mut col, day, "meadow", &json!({ "source": "real", "weather": "snow" })).unwrap();
        assert_eq!(col.sync_status_offline().unwrap(), Required::NoChanges);
        let (usn, val): (i32, Vec<u8>) = col
            .storage
            .db()
            .query_row("select usn, val from config where key = 'memoryForestDays.2026-12'", [], |r| {
                Ok((r.get(0)?, r.get(1)?))
            })
            .unwrap();
        assert_eq!(usn, -1);
        let month: Value = serde_json::from_slice(&val).unwrap();
        assert_eq!(month, json!({ "12": { "s": "meadow", "w": ["rain", "snow"] } }));
    }

    #[test]
    fn memory_curve() {
        // recall is 90% after `stability` days, on the default curve
        assert!((retrievability(10.0, 10.0, "") - 0.9).abs() < 1e-9);
        assert_eq!(stability(r#"{"s":12.5,"d":5.0}"#), Some(12.5));
        assert_eq!(stability(""), None);
    }
}
