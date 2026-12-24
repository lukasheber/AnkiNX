//! JSON command API used by the Switch frontend (see `ankinx_call` in lib.rs).
//!
//! The frontend sends `(command, json args)` and gets back `{"ok": ...}` or
//! `{"error": "...", "kind": "..."}`. This layer owns the [Collection] and
//! mirrors what Anki's own backend does (backend/sync.rs, the reviewer), so the
//! C++ side never handles protobuf or sync details. Scheduling states reach it
//! only as JSON, for the collection's custom scheduling code (scheduling.rs).

use std::collections::BTreeMap;
use std::collections::HashMap;
use std::io::Write;
use std::path::Path;
use std::path::PathBuf;
use std::sync::atomic::AtomicI32;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::sync::Mutex;
use std::thread::JoinHandle;
use std::time::Instant;

use anki::card_rendering::extract_av_tags;
use anki::collection::CollectionBuilder;
use anki::config::StringKey;
use anki::decks::tree::DeckCollapseScope;
use anki::error::SyncErrorKind;
use anki::prelude::*;
use anki::scheduler::answering::CardAnswer;
use anki::scheduler::answering::Rating;
use anki::scheduler::states::SchedulingStates;
use anki::services::SchedulerService;
use anki::storage::SchemaVersion;
use anki::sync::collection::normal::SyncActionRequired;
use anki::sync::collection::protocol::EmptyInput;
use anki::sync::collection::protocol::SyncProtocol;
use anki::sync::http_client::HttpSyncClient;
use anki::sync::request::IntoSyncRequest;
use anki::sync::login::sync_login;
use anki::sync::login::SyncAuth;
use anki_proto::card_rendering::av_tag;
use anki_proto::decks::DeckTreeNode;
use futures::future::AbortHandle;
use futures::future::Abortable;
use reqwest::Client;
use serde::Deserialize;
use serde::Serialize;
use serde_json::json;
use serde_json::Value;

const COLLECTION_FILE: &str = "collection.anki2";
const MEDIA_FOLDER: &str = "collection.media";
const MEDIA_DB: &str = "collection.mdb";
const BACKUP_FOLDER: &str = "backups";
const SYNC_FILE: &str = "sync.json";
/// What Memory Forest remembers between days (src/forest.rs `memory`).
const FOREST_STATE_FILE: &str = "forest-state.json";
/// Memory Forest's live weather (src/weather.rs).
const FOREST_WEATHER_FILE: &str = "forest-weather.json";
const CRASH_LOG: &str = "crash.log";
/// The backend's own log (Anki's and kuma3's messages, and ours on RWKV),
/// next to the app's ankinx.log.
const CORE_LOG: &str = "core.log";
/// The other profiles' folders, in the data folder. The first profile is the
/// data folder itself, where everything was before there were profiles.
const PROFILES_FOLDER: &str = "profiles";
const PROFILES_FILE: &str = "profiles.json";
const MAX_PROFILE_NAME: usize = 40;
/// Rendered maths (SVG). Not in collection.media, so media sync ignores it.
const MATH_CACHE: &str = "cache/math";
const MAX_BACKUPS: usize = 10;
const BACKUP_INTERVAL_SECS: u64 = 30 * 60;
/// The empty undo step a study session starts with (`select_deck`): `undo`
/// stops there.
const SESSION_START: &str = "AnkiNX study session";

/// Saved AnkiWeb login (the password itself is never stored).
#[derive(Serialize, Deserialize, Default, Clone)]
struct SavedLogin {
    username: String,
    hkey: String,
    endpoint: Option<String>,
}

impl SavedLogin {
    fn auth(&self) -> Result<SyncAuth> {
        anki_proto::sync::SyncAuth {
            hkey: self.hkey.clone(),
            endpoint: self.endpoint.clone(),
            io_timeout_secs: None,
        }
        .try_into()
    }
}

/// The card currently on screen, and what answering it will do.
struct Shown {
    card_id: CardId,
    /// As Anki worked them out, or as the collection's custom scheduling
    /// code left them (`set_scheduling_states`).
    states: SchedulingStates,
    /// Each answer's custom data from the custom scheduling code.
    custom_data: crate::scheduling::CustomData,
    shown_at: Instant,
    /// Set when the card asks for a typed answer ({{type:Field}}).
    typing: Option<Typing>,
    /// The answer side as sent by `next_card`, before type-answer comparison.
    answer: String,
}

/// A card's {{type:...}} field, as Anki's reviewer prepares it
/// (qt/aqt/reviewer.py, typeAnsQuestionFilter).
struct Typing {
    expected: String,
    /// False for {{type:nc:...}}: compare ignoring combining characters.
    combining: bool,
    /// {{type:ci:...}} (Anki 26.11): compare ignoring case.
    ignore_case: bool,
    font: String,
    size: u32,
}

/// The "[[type:...]]" placeholder Anki's renderer leaves for the reviewer.
const TYPE_PATTERN_START: &str = "[[type:";

/// Find the first "[[type:...]]": (start, end, inner).
fn find_type_pattern(html: &str) -> Option<(usize, usize, &str)> {
    let start = html.find(TYPE_PATTERN_START)?;
    let inner_start = start + TYPE_PATTERN_START.len();
    let len = html[inner_start..].find("]]")?;
    let inner = &html[inner_start..inner_start + len];
    (!inner.is_empty()).then_some((start, inner_start + len + 2, inner))
}

/// Replace every "[[type:...]]" with `with`.
fn replace_type_patterns(html: &str, with: &str) -> String {
    let mut out = String::new();
    let mut rest = html;
    while let Some((start, end, _)) = find_type_pattern(rest) {
        out.push_str(&rest[..start]);
        out.push_str(with);
        rest = &rest[end..];
    }
    out.push_str(rest);
    out
}

/// Marker in the question's answer box that the app replaces with the text
/// typed so far.
const TYPED_MARKER: &str = "ANKINX_TYPED_ANSWER";

/// Question side of Anki's type-answer filter: work out the expected answer
/// and put an answer box where "[[type:...]]" is. The box is a link the app
/// handles ("anki-typeans:"), standing in for Anki's <input>.
fn prepare_type_answer(
    col: &mut Collection,
    card: &anki::card::Card,
    question: &str,
    tr: &I18n,
) -> Result<(String, Option<Typing>)> {
    use anki::services::CardRenderingService;
    let Some((_, _, inner)) = find_type_pattern(question) else {
        return Ok((question.to_string(), None));
    };
    // As the desktop's typeAnsQuestionFilter: field names can't contain a
    // colon, so what comes before the last one is modifiers, in any order.
    let (modifiers, field) = inner.rsplit_once(':').unwrap_or(("", inner));
    let mut cloze = false;
    let mut combining = true;
    let mut ignore_case = false;
    for modifier in modifiers.split(':') {
        match modifier {
            "cloze" => cloze = true,
            "nc" => combining = false,
            "ci" => ignore_case = true,
            _ => {}
        }
    }
    let note = col.storage.get_note(card.note_id())?.or_not_found(card.note_id())?;
    let notetype = col.get_notetype(note.notetype_id)?.or_not_found(note.notetype_id)?;
    let mut found = None;
    for (index, f) in notetype.fields.iter().enumerate() {
        if f.name == field {
            let mut value = note.fields().get(index).cloned().unwrap_or_default();
            if cloze {
                value = col
                    .extract_cloze_for_typing(anki_proto::card_rendering::ExtractClozeForTypingRequest {
                        text: value,
                        ordinal: card.template_idx() as u32 + 1,
                    })?
                    .val;
            }
            found = Some((value, f.config.font_name.clone(), f.config.font_size));
            break;
        }
    }
    let field_exists = found.is_some();
    let Some((expected, font, size)) = found.filter(|(value, ..)| !value.is_empty()) else {
        // As Anki: a cloze with nothing to type or an unknown field gets a
        // warning; an empty field just loses the box.
        let warning = if cloze {
            tr.studying_please_run_toolsempty_cards().to_string()
        } else if !field_exists {
            tr.studying_type_answer_unknown_field(field).to_string()
        } else {
            String::new()
        };
        return Ok((replace_type_patterns(question, &without_bidi_isolates(&warning)), None));
    };
    let box_html = format!(
        "<center><a href=\"anki-typeans:\" id=\"typeans\" class=\"typeans-box\" \
         style=\"font-family: '{font}'; font-size: {size}px;\">{TYPED_MARKER}</a></center>"
    );
    Ok((
        replace_type_patterns(question, &box_html),
        Some(Typing { expected, combining, ignore_case, font, size }),
    ))
}

/// Answer side of Anki's type-answer filter (typeAnsAnswerFilter): the
/// comparison of `typed` with the expected answer replaces "[[type:...]]".
/// Whether the note has `tag` (ignoring case, as Anki compares tags).
fn note_has_tag(col: &Collection, nid: NoteId, tag: &str) -> Result<bool> {
    Ok(col
        .storage
        .get_note(nid)?
        .is_some_and(|note| note.tags.iter().any(|t| t.eq_ignore_ascii_case(tag))))
}

fn compare_type_answer(col: &mut Collection, answer: &str, typing: Option<&Typing>, typed: &str) -> Result<String> {
    use anki::services::CardRenderingService;
    let Some(typing) = typing else {
        return Ok(replace_type_patterns(answer, ""));
    };
    let without_hr = answer.replace("<hr id=answer>", "");
    let had_hr = without_hr.len() != answer.len();
    if had_hr && find_type_pattern(&without_hr).is_none() {
        return Ok(answer.to_string());
    }
    let compared = col
        .compare_answer(anki_proto::card_rendering::CompareAnswerRequest {
            expected: typing.expected.clone(),
            provided: typed.to_string(),
            combining: typing.combining,
            ignore_case: typing.ignore_case,
        })?
        .val;
    let mut block = format!(
        "<div style=\"font-family: '{}'; font-size: {}px\">{compared}</div>",
        typing.font, typing.size
    );
    if had_hr {
        // As Anki: keep the separator above the comparison with {{FrontSide}}.
        block = format!("<hr id=answer>{block}");
    }
    Ok(replace_type_patterns(&without_hr, &block))
}

struct MediaSync {
    abort: AbortHandle,
    task: JoinHandle<Result<()>>,
    /// AnkiWeb's media usn when this sync began, once known (-1 before):
    /// how far the media database's lastUsn has to go.
    server_usn: Arc<AtomicI32>,
    /// Why AnkiWeb's media usn isn't known, if asking failed.
    usn_error: Arc<Mutex<Option<String>>>,
    /// The media database's files and lastUsn when this sync began, read
    /// before it starts: on the console a file open for writing can't be
    /// opened again, so the database is unreadable while it runs.
    start: Option<(i64, i32)>,
}

/// The collection's progress, which Anki's long operations (the media sync
/// among them) report to. Anki keeps its type in a private module, so it can
/// only be handed to the collection and read back through its Debug form.
struct SharedProgress {
    attach: Box<dyn Fn(&mut CollectionBuilder) + Send + Sync>,
    read: Box<dyn Fn() -> String + Send + Sync>,
    /// Ask the operation running to stop (Anki's `want_abort`): it ends with
    /// [AnkiError::Interrupted] at its next progress update.
    abort: Box<dyn Fn() + Send + Sync>,
    /// Forget the last progress (a new media sync starts from nothing).
    clear: Box<dyn Fn() + Send + Sync>,
}

impl SharedProgress {
    fn new() -> Self {
        let state = Arc::new(Mutex::new(Default::default()));
        let shared = state.clone();
        let attach = Box::new(move |builder: &mut CollectionBuilder| {
            builder.set_shared_progress_state(shared.clone());
        });
        let aborted = state.clone();
        let abort = Box::new(move || {
            if let Ok(mut guard) = aborted.lock() {
                guard.want_abort = true;
            }
        });
        let cleared = state.clone();
        let clear = Box::new(move || {
            if let Ok(mut guard) = cleared.lock() {
                guard.last_progress = None;
            }
        });
        let read = Box::new(move || match state.lock() {
            Ok(guard) => format!("{:?}", guard.last_progress),
            Err(_) => String::new(),
        });
        SharedProgress { attach, read, abort, clear }
    }

    /// The media sync's (downloaded files, downloaded deletions), if it is
    /// what reported last.
    fn media_downloads(&self) -> Option<(i64, i64)> {
        media_downloads(&(self.read)())
    }

    /// The optimizer's (current iteration, total iterations, reviews, whether
    /// it is calibrating dynamic desired retention), if it reported last.
    fn optimizing(&self) -> Option<(i64, i64, i64, bool)> {
        optimizing(&(self.read)())
    }

    /// Files and deletions the media sync moved either way, if it is what
    /// reported last.
    fn media_transfers(&self) -> Option<i64> {
        media_transfers(&(self.read)())
    }
}

/// A number in Anki's Debug form of a progress: `name: 12`.
fn debug_field(debug: &str, name: &str) -> Option<i64> {
    let rest = &debug[debug.find(&format!("{name}: "))? + name.len() + 2..];
    let digits: String = rest.chars().take_while(char::is_ascii_digit).collect();
    digits.parse().ok()
}

/// Reads `Some(MediaSync(MediaSyncProgress { .., downloaded_files: 12,
/// downloaded_deletions: 0, .. }))`.
fn media_downloads(debug: &str) -> Option<(i64, i64)> {
    if !debug.starts_with("Some(MediaSync(") {
        return None;
    }
    Some((debug_field(debug, "downloaded_files")?, debug_field(debug, "downloaded_deletions")?))
}

/// Downloads, deletions and uploads of a media sync's progress, together.
/// Anki records them unthrottled, so the last progress has the final counts.
fn media_transfers(debug: &str) -> Option<i64> {
    if !debug.starts_with("Some(MediaSync(") {
        return None;
    }
    ["downloaded_files", "downloaded_deletions", "uploaded_files", "uploaded_deletions"]
        .iter()
        .map(|name| debug_field(debug, name))
        .sum()
}

/// Reads `Some(ComputeParams(ComputeParamsProgress { current_iteration: 3,
/// total_iterations: 10, reviews: 1200, .., phase: OptimizingFsrsParams }))`.
fn optimizing(debug: &str) -> Option<(i64, i64, i64, bool)> {
    if !debug.starts_with("Some(ComputeParams(") {
        return None;
    }
    Some((
        debug_field(debug, "current_iteration")?,
        debug_field(debug, "total_iterations")?,
        debug_field(debug, "reviews")?,
        debug.contains("phase: TrainingDynamicDesiredRetention"),
    ))
}

/// An FSRS optimization (`optimize`) on its own thread, which has the
/// collection until it ends (Anki's optimizer needs it the whole time; the
/// collection is opened in exclusive mode, so there can't be a second one).
struct Optimizing {
    task: JoinHandle<(Collection, Result<crate::optimize::Outcome>)>,
    deck_id: DeckId,
    config_id: DeckConfigId,
    stage: Arc<std::sync::atomic::AtomicU8>,
    cancelled: Arc<std::sync::atomic::AtomicBool>,
}

/// Ask AnkiWeb where its media history ends (the media sync's first
/// request, which Anki then skips when given the answer).
async fn media_server_usn(auth: SyncAuth, client: Client) -> Result<Usn> {
    use anki::sync::media::begin::SyncBeginRequest;
    use anki::sync::media::protocol::MediaSyncProtocol;
    let client_version = format!(
        "anki,{} ({}),{}",
        anki::version::version(),
        anki::version::buildhash(),
        std::env::consts::OS
    );
    let reply = HttpSyncClient::new(auth, client)
        .begin(SyncBeginRequest { client_version }.try_into_sync_request()?)
        .await?
        .json_result()?;
    Ok(reply.usn)
}

/// The media database's files present on this console and how far its
/// sync has got (Anki keeps it in WAL mode: readable while syncing).
fn read_media_db(path: &Path) -> rusqlite::Result<(i64, i32)> {
    let db = rusqlite::Connection::open(path)?;
    db.busy_timeout(std::time::Duration::from_millis(250))?;
    let files = db.query_row("select count(*) from media where csum is not null", [], |r| r.get(0))?;
    let usn = db.query_row("select lastUsn from meta", [], |r| r.get(0))?;
    Ok((files, usn))
}

struct State {
    /// The data folder: what all profiles share (the maths cache, the crash
    /// log, the forest's weather) and [PROFILES_FILE].
    root: PathBuf,
    /// The folder of the profile in use: its collection, media, backups,
    /// AnkiWeb login and forest. `root` itself for the first profile.
    base: PathBuf,
    profiles: Profiles,
    /// How many profiles there are, the first included (for `status`).
    profile_count: usize,
    tr: I18n,
    col: Option<Collection>,
    shown: Option<Shown>,
    login: Option<SavedLogin>,
    media_sync: Option<MediaSync>,
    /// Given to every collection opened, for the media sync's progress.
    progress: SharedProgress,
    /// Error from the last finished media sync, reported once.
    media_error: Option<String>,
    /// Whether the last finished media sync moved any file, reported once.
    media_changed: bool,
    /// Typesets card maths; created when first needed (see math.rs).
    math: Option<crate::math::MathRenderer>,
    /// Streak and pace for the deck list, computed once per Anki day.
    daily: Option<DailyStats>,
    /// Memory Forest's last page data, the same again until what it is grown
    /// from changes (see `forest`).
    forest: Option<ForestCache>,
    /// A sync has finished this session: the review log is all there.
    synced: bool,
    /// An FSRS optimization while it runs (it has the collection).
    optimizing: Option<Optimizing>,
    /// How the last one ended, until `optimize_status` has reported it.
    optimize_report: Option<Value>,
    /// Its optimized parameters, until applied (`set_deck_options`
    /// `apply_optimized`) or another one starts: (deck, preset, outcome).
    optimized: Option<(DeckId, DeckConfigId, crate::optimize::Outcome)>,
    /// The RWKV models (romfs:/rwkv on the console), if the app has them,
    /// and the size to run (`init`'s `rwkv_size`: "small", the default, or "tiny").
    rwkv_models: Option<PathBuf>,
    rwkv_size: crate::rwkv::ModelSize,
    /// RWKV's "one model for both schedulers" (`init`'s `rwkv_single_model`; off).
    rwkv_single_model: bool,
    /// RWKV for the open collection: running (`Ok`), or why not.
    rwkv: Option<std::result::Result<crate::rwkv::Run, crate::rwkv::Off>>,
    runtime: tokio::runtime::Runtime,
    client: Client,
}

static STATE: Mutex<Option<State>> = Mutex::new(None);

/// Memory Forest's page as last worked out, under two keys (both with the day,
/// the scenery and the options): `quick` with the collection's modification
/// time, `full` with what the forest is grown from (forest::key).
struct ForestCache {
    quick: String,
    full: String,
    page: Value,
}

/// From the review log, for the deck list: the study streak up to yesterday
/// and the average answering time. Reading every card and a year of reviews
/// is too slow for each refresh on the console, so this is kept for the day.
#[derive(Clone, Copy)]
struct DailyStats {
    /// Anki's day number (`days_elapsed`) these were computed for.
    day: u32,
    /// Consecutive days with reviews, ending yesterday.
    streak_before_today: u32,
    /// Average seconds per review over the last 30 days; 0 with too few.
    secs_per_card: f32,
}

/// How far back the streak is counted (shown as "400+" beyond).
const STREAK_DAYS: u32 = 400;

/// Each day's reviews and the milliseconds they took, by days ago (0 today),
/// over the last `days` days: what Anki's Reviews graph counts (every kind
/// but manual and rescheduled entries; stats/graphs/reviews.rs), with its
/// day boundaries. One query: rslib's `graphs` also reads every card and
/// works out a dozen other graphs, seconds on the console for a big collection.
fn review_days(col: &Collection, next_day_at: i64, days: u32) -> anki::error::Result<HashMap<i64, (u64, u64)>> {
    // (as graph_data: from the start of the day `days + 1` days back)
    let since_ms = (next_day_at - (days as i64 + 1) * 86_400) * 1000;
    // (integer division truncates toward zero in SQLite as in Rust: the
    // graph's `elapsed_secs / 86_400`)
    let mut st = col.storage.db().prepare(
        "select (?1 - id / 1000) / 86400, count(), coalesce(sum(time), 0) from revlog \
         where id >= ?2 and type not in (4, 5) group by 1",
    )?;
    let mut rows = st.query([next_day_at, since_ms])?;
    let mut out = HashMap::new();
    while let Some(r) = rows.next()? {
        out.insert(r.get::<_, i64>(0)?, (r.get::<_, i64>(1)? as u64, r.get::<_, i64>(2)?.max(0) as u64));
    }
    Ok(out)
}

/// The streak up to yesterday and the recent pace, from [review_days].
fn daily_stats_from(day: u32, reviews: &HashMap<i64, (u64, u64)>) -> DailyStats {
    let count = |ago: i64| reviews.get(&ago).map_or(0, |r| r.0);
    let streak_before_today = (1..STREAK_DAYS as i64).take_while(|&d| count(d) > 0).count() as u32;
    let (n, millis) = (0..30).fold((0, 0), |(n, m), d| {
        let (c, t) = reviews.get(&d).copied().unwrap_or((0, 0));
        (n + c, m + t)
    });
    let secs_per_card = if n >= 10 { millis as f32 / 1000.0 / n as f32 } else { 0.0 };
    DailyStats { day, streak_before_today, secs_per_card }
}

/// Error returned to the frontend: a user-facing message plus a machine kind.
pub struct ApiError {
    message: String,
    kind: &'static str,
}

impl ApiError {
    fn new(kind: &'static str, message: impl Into<String>) -> Self {
        ApiError {
            message: without_bidi_isolates(&message.into()),
            kind,
        }
    }

    fn anki(err: AnkiError, tr: &I18n) -> Self {
        let kind = match &err {
            AnkiError::SyncError { source } if source.kind == SyncErrorKind::AuthFailed => "auth",
            AnkiError::SyncError { .. } => "sync",
            AnkiError::NetworkError { .. } => "network",
            AnkiError::Interrupted => "interrupted",
            AnkiError::CollectionNotOpen => "not_open",
            _ => "backend",
        };
        ApiError::new(kind, err.message(tr))
    }

    pub fn to_json(&self) -> Value {
        json!({ "error": self.message, "kind": self.kind })
    }
}

type ApiResult = std::result::Result<Value, ApiError>;

/// Entry point: run `cmd` with JSON `args`.
pub fn call(cmd: &str, args: &str) -> ApiResult {
    let args: Value = if args.trim().is_empty() {
        Value::Null
    } else {
        serde_json::from_str(args).map_err(|e| ApiError::new("args", e.to_string()))?
    };

    // An update's download: its own thread and state, never the state lock
    // (polled from the UI while the collection may be busy).
    match cmd {
        "download_update" => return download_update(&args),
        "update_status" => return Ok(crate::update::status()),
        "update_pause" => {
            crate::update::pause(args.get("paused").and_then(Value::as_bool).unwrap_or(false));
            return Ok(json!({}));
        }
        _ => {}
    }

    let mut guard = STATE.lock().unwrap_or_else(|e| e.into_inner());
    if cmd == "init" {
        return init(&mut guard, &args);
    }
    if cmd == "shutdown" {
        return shutdown(&mut guard);
    }
    if cmd == "forest_weather" {
        // `forest_weather {city}`: the live weather for Memory Forest, fetched if
        // due (src/weather.rs). Network requests: made without the state lock.
        let city = args.get("city").and_then(Value::as_str).unwrap_or("").to_string();
        let (client, runtime, path) = {
            let state = guard
                .as_ref()
                .ok_or_else(|| ApiError::new("not_initialized", "init has not been called"))?;
            (state.client.clone(), state.runtime.handle().clone(), state.root.join(FOREST_WEATHER_FILE))
        };
        drop(guard);
        return Ok(runtime.block_on(crate::weather::refresh(&path, &city, &client)));
    }
    if cmd == "check_update" {
        // A slow network request: made without holding the state lock, so
        // the deck list etc. keep working meanwhile.
        let (client, runtime) = {
            let state = guard
                .as_ref()
                .ok_or_else(|| ApiError::new("not_initialized", "init has not been called"))?;
            (state.client.clone(), state.runtime.handle().clone())
        };
        drop(guard);
        return runtime
            .block_on(crate::update::check(&client))
            .map_err(|e| ApiError::new("network", e));
    }
    let state = guard
        .as_mut()
        .ok_or_else(|| ApiError::new("not_initialized", "init has not been called"))?;
    match cmd {
        "status" => state.status(),
        "open" => state.open(),
        "close" => state.close(),
        "profiles" => state.list_profiles(),
        "add_profile" => state.add_profile(&args),
        "rename_profile" => state.rename_profile(&args),
        "delete_profile" => state.delete_profile(&args),
        "switch_profile" => state.switch_profile(&args),
        "list_backups" => state.list_backups(),
        "backup_now" => state.backup_now(),
        "restore_backup" => state.restore_backup(&args),
        "check_database" => state.check_database(),
        "deck_tree" => state.deck_tree(),
        "deck_names" => state.deck_names(),
        "set_collapsed" => state.set_collapsed(&args),
        "select_deck" => state.select_deck(&args),
        "deck_overview" => state.deck_overview(&args),
        "stats" => state.stats(&args),
        "browse" => state.browse(&args),
        "preview_card" => state.preview_card(&args),
        "deck_options" => state.deck_options(&args),
        "set_deck_options" => {
            let saved = state.set_deck_options(&args)?;
            state.follow_rwkv_presets();
            Ok(saved)
        }
        "custom_study_defaults" => state.custom_study_defaults(&args),
        "custom_study" => state.custom_study(&args),
        "filtered_deck" => state.filtered_deck(&args),
        "next_card" => state.next_card(&args),
        "set_scheduling_states" => state.set_scheduling_states(&args),
        "answer" => state.answer(&args),
        "type_answer" => state.type_answer(&args),
        "undo" => state.undo(),
        "redo" => state.redo(),
        "card_action" => state.card_action(&args),
        "card_info" => state.card_info(&args),
        "card_types" => state.card_types(),
        "login" => state.login(&args),
        "logout" => state.logout(),
        "sync" => state.sync(),
        "full_sync" => state.full_sync(&args),
        "media_sync_status" => state.media_sync_status(),
        "media_sync_progress" => state.media_sync_progress(),
        "optimize" => state.optimize(&args),
        "optimize_status" => state.optimize_status(),
        "optimize_cancel" => state.optimize_cancel(),
        "rwkv_status" => state.rwkv_status(),
        "rwkv_refresh" => state.rwkv_refresh(),
        "rwkv_set_model" => state.rwkv_set_model(&args),
        "forest" => state.forest(&args),
        "forest_seen" => state.forest_seen(&args),
        "forest_recap" => state.forest_recap(&args),
        _ => Err(ApiError::new("unknown_command", format!("unknown command: {cmd}"))),
    }
}

fn str_arg<'a>(args: &'a Value, key: &str) -> std::result::Result<&'a str, ApiError> {
    args.get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| ApiError::new("args", format!("missing string argument '{key}'")))
}

fn i64_arg(args: &Value, key: &str) -> std::result::Result<i64, ApiError> {
    args.get(key)
        .and_then(Value::as_i64)
        .ok_or_else(|| ApiError::new("args", format!("missing integer argument '{key}'")))
}

/// `init {base_dir, langs: [..]}`: set the data folder and UI languages. The
/// profile last switched to is the one in use.
fn init(slot: &mut Option<State>, args: &Value) -> ApiResult {
    if let Some(state) = slot.as_mut() {
        return state.status();
    }
    let root = PathBuf::from(str_arg(args, "base_dir")?);
    let mut profiles: Profiles = crate::files::read_json(&root.join(PROFILES_FILE)).unwrap_or_default();
    let others = profile_ids(&root);
    if !others.contains(&profiles.current) {
        profiles.current.clear(); // its folder is gone (deleted on a computer)
    }
    let base = profile_dir(&root, &profiles.current);
    let langs: Vec<String> = args
        .get("langs")
        .and_then(Value::as_array)
        .map(|a| a.iter().filter_map(|v| v.as_str().map(String::from)).collect())
        .unwrap_or_default();
    for dir in [base.clone(), base.join(MEDIA_FOLDER), base.join(BACKUP_FOLDER)] {
        std::fs::create_dir_all(&dir)
            .map_err(|e| ApiError::new("io", format!("{}: {e}", dir.display())))?;
    }
    log_panics_to(root.join(CRASH_LOG));
    start_core_log(&root);
    crate::threads::start(); // (after the log: it says how it went)
    let runtime = tokio::runtime::Builder::new_multi_thread()
        .worker_threads(1)
        .enable_all()
        .build()
        .map_err(|e| ApiError::new("runtime", e.to_string()))?;
    // http1 only, as in Anki's backend (AnkiWeb's proxies don't do http2).
    let client = Client::builder()
        .http1_only()
        .build()
        .map_err(|e| ApiError::new("network", e.to_string()))?;
    let login = saved_login(&base);
    *slot = Some(State {
        root,
        base,
        profiles,
        profile_count: others.len() + 1,
        tr: I18n::new(&langs),
        col: None,
        shown: None,
        login,
        media_sync: None,
        progress: SharedProgress::new(),
        media_error: None,
        media_changed: false,
        math: None,
        daily: None,
        forest: None,
        synced: false,
        optimizing: None,
        optimize_report: None,
        optimized: None,
        rwkv_models: args.get("rwkv_models").and_then(Value::as_str).filter(|p| !p.is_empty()).map(PathBuf::from),
        rwkv_size: crate::rwkv::ModelSize::parse(args.get("rwkv_size").and_then(Value::as_str).unwrap_or("")),
        rwkv_single_model: args.get("rwkv_single_model").and_then(Value::as_bool).unwrap_or(false),
        rwkv: None,
        runtime,
        client,
    });
    slot.as_mut().unwrap().status()
}

/// [PROFILES_FILE]: the profile in use (its folder in [PROFILES_FOLDER], ""
/// for the first profile) and the names profiles were given. A folder made
/// by hand in [PROFILES_FOLDER] is a profile too, called as its folder.
#[derive(Serialize, Deserialize, Default)]
#[serde(default)]
struct Profiles {
    current: String,
    names: BTreeMap<String, String>,
}

fn profile_dir(root: &Path, id: &str) -> PathBuf {
    if id.is_empty() {
        root.to_path_buf()
    } else {
        root.join(PROFILES_FOLDER).join(id)
    }
}

/// The profiles after the first: the folders in [PROFILES_FOLDER].
fn profile_ids(root: &Path) -> Vec<String> {
    let mut ids: Vec<String> = std::fs::read_dir(root.join(PROFILES_FOLDER))
        .into_iter()
        .flatten()
        .filter_map(|e| e.ok())
        .filter(|e| e.path().is_dir())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .collect();
    ids.sort();
    ids
}

/// A folder for a new profile called `name`: its ASCII letters and digits
/// (any name is safe on the SD card that way), told apart by a number from
/// the folders there are; the SD card's file system ignores case.
fn new_profile_id(root: &Path, name: &str) -> String {
    let words: String = name.chars().map(|c| if c.is_ascii_alphanumeric() { c } else { ' ' }).collect();
    let mut slug = words.split_whitespace().collect::<Vec<_>>().join("-");
    slug.truncate(24);
    let slug = match slug.trim_end_matches('-') {
        "" => "profile",
        slug => slug,
    };
    let taken: Vec<String> = profile_ids(root).iter().map(|id| id.to_lowercase()).collect();
    std::iter::once(slug.to_string())
        .chain((2..).map(|n| format!("{slug}-{n}")))
        .find(|id| !taken.contains(&id.to_lowercase()))
        .unwrap()
}

/// Delete a folder and all in it. Each folder is listed, then emptied: not
/// `std::fs::remove_dir_all`, which deletes from a folder it is still reading.
fn remove_tree(dir: &Path) -> std::io::Result<()> {
    let paths = std::fs::read_dir(dir)?
        .map(|e| e.map(|e| e.path()))
        .collect::<std::io::Result<Vec<PathBuf>>>()?;
    for path in paths {
        if path.is_dir() {
            remove_tree(&path)?;
        } else {
            std::fs::remove_file(&path)?;
        }
    }
    std::fs::remove_dir(dir)
}

fn saved_login(dir: &Path) -> Option<SavedLogin> {
    crate::files::read_json(&dir.join(SYNC_FILE))
}

/// Anki's `Collection::full_download` (rslib/src/sync/collection/download.rs),
/// with its file handling changed for Horizon, where a file that is open for
/// writing can't be opened again ("target locked"). Anki writes the download
/// through a second handle to a `NamedTempFile` it still holds open, then has
/// SQLite open it a third time; on the Switch the first of those fails. Here
/// each step opens and closes the file in turn. The collection is replaced
/// by rename, as in Anki (shim/horizon_fixes.h deletes the old file first).
async fn full_download(col: Collection, col_path: &Path, auth: SyncAuth, client: Client) -> Result<()> {
    col.close(None)?;
    let request = EmptyInput::default().try_into_sync_request()?;
    let data = HttpSyncClient::new(auth, client).download(request).await?.data;

    let temp = col_path.with_extension("download");
    let io = |op: &str, e: std::io::Error| {
        AnkiError::from(std::io::Error::new(e.kind(), format!("{op} {}: {e}", temp.display())))
    };
    let _ = std::fs::remove_file(&temp); // left over from an interrupted download
    {
        let mut file = std::fs::File::create(&temp).map_err(|e| io("create", e))?;
        file.write_all(&data).map_err(|e| io("write", e))?;
        file.sync_all().map_err(|e| io("sync", e))?;
    }
    drop(data);
    // Check that it's a valid collection, as Anki does.
    let checked = CollectionBuilder::new(&temp).set_check_integrity(true).build();
    let checked = checked.and_then(|col| col.close(None));
    // Mark it as in sync: Anki runs "update col set ls=mod" here through its
    // (crate-private) storage handle.
    let marked = checked.and_then(|()| sqlite_exec(&temp, "update col set ls=mod"));
    if let Err(e) = marked {
        let _ = std::fs::remove_file(&temp);
        return Err(e);
    }
    std::fs::rename(&temp, col_path).map_err(|e| io("rename", e))
}

/// Replace the collection at `col_path` with the one in a .colpkg (Anki's
/// backups: "collection.anki21b", zstd; older packages: "collection.anki21"),
/// through a checked temporary file renamed into place, as full_download
/// does for Horizon. Marked as needing a full sync, as Anki's importer does.
fn restore_colpkg(colpkg: &Path, col_path: &Path) -> Result<()> {
    let temp = col_path.with_extension("restore");
    let io = |e: std::io::Error| AnkiError::from(std::io::Error::new(e.kind(), format!("{}: {e}", colpkg.display())));
    let zip_err = |e: zip::result::ZipError| AnkiError::from(std::io::Error::other(format!("{}: {e}", colpkg.display())));
    let _ = std::fs::remove_file(&temp);
    let written = (|| -> Result<()> {
        let mut zip = zip::ZipArchive::new(std::fs::File::open(colpkg).map_err(io)?).map_err(zip_err)?;
        let mut out = std::fs::File::create(&temp).map_err(io)?;
        if zip.index_for_name("collection.anki21b").is_some() {
            let mut entry = zip.by_name("collection.anki21b").map_err(zip_err)?;
            zstd::stream::copy_decode(&mut entry, &mut out).map_err(io)?;
        } else {
            let mut entry = zip.by_name("collection.anki21").map_err(zip_err)?;
            std::io::copy(&mut entry, &mut out).map_err(io)?;
        }
        out.sync_all().map_err(io)?;
        drop(out);
        let mut col = CollectionBuilder::new(&temp).set_check_integrity(true).build()?;
        col.set_schema_modified()?;
        col.set_modified()?;
        col.close(None)
    })();
    if let Err(e) = written {
        let _ = std::fs::remove_file(&temp);
        return Err(e);
    }
    std::fs::rename(&temp, col_path).map_err(io)
}

/// A download or a restored backup replaces the collection in two steps on
/// Horizon (the old file goes, the new one takes its name). If the console
/// went off between them, finish: opening would make an empty collection.
/// With the collection there, what an interrupted one left is only in the way.
fn recover_collection(col_path: &Path) {
    let missing = !col_path.exists();
    for temp in ["download", "restore"].map(|ext| col_path.with_extension(ext)) {
        if !temp.exists() {
            continue;
        }
        if missing && !col_path.exists() {
            // (whole, or it isn't the one that was to take its place)
            let checked = CollectionBuilder::new(&temp).set_check_integrity(true).build();
            if checked.and_then(|col| col.close(None)).is_ok() {
                let _ = std::fs::rename(&temp, col_path);
            }
        } else {
            let _ = std::fs::remove_file(&temp);
        }
    }
}

/// Run `sql` on the database at `path` with a short-lived SQLite connection.
fn sqlite_exec(path: &Path, sql: &str) -> Result<()> {
    use libsqlite3_sys as ffi;
    use std::ffi::CString;
    let fail = |what: &str| AnkiError::from(std::io::Error::other(format!("{what}: {}", path.display())));
    let c_path = CString::new(path.to_string_lossy().as_bytes()).map_err(|_| fail("bad path"))?;
    let c_sql = CString::new(sql).map_err(|_| fail("bad sql"))?;
    unsafe {
        let mut db = std::ptr::null_mut();
        let rc = ffi::sqlite3_open_v2(c_path.as_ptr(), &mut db, ffi::SQLITE_OPEN_READWRITE, std::ptr::null());
        let result = if rc != ffi::SQLITE_OK {
            Err(fail(&format!("sqlite open failed ({rc})")))
        } else {
            let rc = ffi::sqlite3_exec(db, c_sql.as_ptr(), None, std::ptr::null_mut(), std::ptr::null_mut());
            if rc == ffi::SQLITE_OK {
                Ok(())
            } else {
                Err(fail(&format!("sqlite exec failed ({rc})")))
            }
        };
        ffi::sqlite3_close(db); // also when open failed, as SQLite requires
        result
    }
}

/// Write the backend's log messages to CORE_LOG in `root` (Anki rotates it at
/// 50 MB): warnings and errors from Anki, and information from RWKV (kuma3's
/// timings, and ours: memory, sizes), unless RUST_LOG says otherwise.
fn start_core_log(root: &Path) {
    use tracing_subscriber::layer::SubscriberExt;
    let path = root.join(CORE_LOG);
    // (the previous run's, as the app keeps ankinx.old.log)
    let _ = std::fs::rename(&path, root.join("core.old.log"));
    let filter = tracing_subscriber::EnvFilter::try_from_default_env()
        .unwrap_or_else(|_| tracing_subscriber::EnvFilter::new("warn,anki::scheduler::rwkv=info,anki_switch_core=info"));
    let subscriber = tracing_subscriber::registry().with(filter).with(
        tracing_subscriber::fmt::layer().with_ansi(false).with_writer(AppendFile(path, Default::default())),
    );
    if tracing::subscriber::set_global_default(subscriber).is_err() {
        return; // (already started: init after shutdown)
    }
    tracing::info!(version = env!("CARGO_PKG_VERSION"), memory = %crate::sysinfo::memory_text(), process = %crate::sysinfo::process_memory().map_or("unknown".into(), |m| m.to_string()), "AnkiNX core started");
}

/// The log file, opened for each message and closed after it: on the console
/// a file open for writing can't be opened by anyone else, so a log kept
/// open can't be read (over the network, say) until the app exits. One
/// message at a time: for the same reason a second thread's open would fail
/// while the first writes, and its message would be lost.
struct AppendFile(PathBuf, std::sync::Mutex<()>);

/// A message's writer: the file, and the turn to write it.
struct LogTurn<'a> {
    file: Option<std::fs::File>,
    _turn: std::sync::MutexGuard<'a, ()>,
}

impl std::io::Write for LogTurn<'_> {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        match &mut self.file {
            Some(file) => file.write(buf),
            None => Ok(buf.len()),
        }
    }

    fn flush(&mut self) -> std::io::Result<()> {
        self.file.as_mut().map_or(Ok(()), std::io::Write::flush)
    }
}

impl<'a> tracing_subscriber::fmt::MakeWriter<'a> for AppendFile {
    type Writer = LogTurn<'a>;

    fn make_writer(&'a self) -> Self::Writer {
        let turn = self.1.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let file = std::fs::OpenOptions::new().create(true).append(true).open(&self.0).ok();
        LogTurn { file, _turn: turn }
    }
}

/// Append panics to `path` before the default report. On the Switch, panics
/// abort the process (panic=abort) and the system only says "The software was
/// closed because an error occurred", so this file is the only trace.
fn log_panics_to(path: PathBuf) {
    static INSTALLED: std::sync::Once = std::sync::Once::new();
    INSTALLED.call_once(|| {
        let default_hook = std::panic::take_hook();
        std::panic::set_hook(Box::new(move |info| {
            use std::io::Write;
            let thread = std::thread::current();
            let entry = format!(
                "{} AnkiNX {} (Anki {}), thread '{}': {info}\n",
                chrono::Local::now().format("%Y-%m-%d %H:%M:%S"),
                env!("CARGO_PKG_VERSION"),
                anki::version::version(),
                thread.name().unwrap_or("?"),
            );
            if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(&path) {
                let _ = file.write_all(entry.as_bytes());
            }
            default_hook(info);
        }));
    });
}

/// `shutdown`: close the collection (with backup), then stop the async runtime
/// and wait for its threads. Call before the app exits: on the Switch, libnx
/// shuts the socket service down after main() returns, and a runtime thread
/// still waiting on a socket then fails and aborts the process ("The software
/// was closed because an error occurred"). Afterwards, `init` starts over.
fn shutdown(slot: &mut Option<State>) -> ApiResult {
    crate::update::stop();
    let Some(mut state) = slot.take() else {
        return Ok(json!({}));
    };
    // (a replay under way ends early: it is done again next time)
    Collection::rwkv_offline_stop();
    let closed = state.close();
    let State {
        runtime, client, ..
    } = state;
    drop(client); // its connection pool lives on the runtime
    runtime.shutdown_timeout(std::time::Duration::from_secs(3));
    crate::threads::stop();
    closed
}

/// `download_update {url, path, version, size?, digest?}`: download the
/// .nro of `version` to `path` in the background (src/update.rs);
/// `update_status` reports progress, `update_pause` holds it.
fn download_update(args: &Value) -> ApiResult {
    crate::update::start(crate::update::Request {
        url: str_arg(args, "url")?.to_string(),
        path: PathBuf::from(str_arg(args, "path")?),
        version: str_arg(args, "version")?.to_string(),
        size: args.get("size").and_then(Value::as_u64).unwrap_or(0),
        digest: args.get("digest").and_then(Value::as_str).map(str::to_string),
    })
    .map(|()| json!({}))
    .map_err(|e| ApiError::new("busy", e))
}

impl State {
    fn err(&self, err: AnkiError) -> ApiError {
        ApiError::anki(err, &self.tr)
    }

    fn col(&mut self) -> std::result::Result<&mut Collection, ApiError> {
        self.collect_optimize();
        if self.optimizing.is_some() {
            return Err(ApiError::new("busy", "the collection is busy optimizing FSRS parameters"));
        }
        self.col
            .as_mut()
            .ok_or_else(|| ApiError::new("not_open", "the collection is not open"))
    }

    fn builder(&self) -> CollectionBuilder {
        let mut builder = CollectionBuilder::new(self.base.join(COLLECTION_FILE));
        builder
            .set_media_paths(self.base.join(MEDIA_FOLDER), self.base.join(MEDIA_DB))
            .set_tr(self.tr.clone());
        (self.progress.attach)(&mut builder);
        builder
    }

    fn status(&mut self) -> ApiResult {
        // Local changes not yet on AnkiWeb (Anki's offline check, no network):
        // "none", "normal" or "full"; null when the collection is closed.
        let sync_needed = self.col.as_mut().and_then(|col| col.sync_status_offline().ok()).map(|r| {
            use anki_proto::sync::sync_status_response::Required;
            match r {
                Required::NoChanges => "none",
                Required::NormalSync => "normal",
                Required::FullSync => "full",
            }
        });
        Ok(json!({
            "base_dir": self.root.to_string_lossy(),
            "profile": self.profiles.current,
            "profile_name": self.profile_name(&self.profiles.current),
            "profile_dir": self.base.to_string_lossy(),
            "profile_count": self.profile_count,
            "media_dir": self.base.join(MEDIA_FOLDER).to_string_lossy(),
            "collection_exists": self.base.join(COLLECTION_FILE).exists(),
            // (an optimization has it meanwhile: still open)
            "open": self.col.is_some() || self.optimizing.is_some(),
            "username": self.login.as_ref().map(|l| l.username.clone()),
            "sync_needed": sync_needed,
        }))
    }

    /// Open (or create) the collection.
    fn open(&mut self) -> ApiResult {
        self.collect_optimize();
        if self.col.is_none() && self.optimizing.is_none() {
            recover_collection(&self.base.join(COLLECTION_FILE));
            self.col = Some(self.builder().build().map_err(|e| self.err(e))?);
            self.after_open();
        }
        self.status()
    }

    /// What Anki's backend does once it has opened a collection, and RWKV:
    /// FSRS-7 states written by other clients repaired (skipped while the
    /// collection hasn't changed since the last scan), then RWKV started for
    /// presets set to it on the desktop (src/rwkv.rs). Neither stops the
    /// collection from opening.
    fn after_open(&mut self) {
        let Some(col) = self.col.as_mut() else {
            return;
        };
        let started = Instant::now();
        match col.repair_foreign_fsrs_memory_states_on_open() {
            Ok(0) => {}
            Ok(repaired) => tracing::info!(repaired, ms = started.elapsed().as_millis() as u64, "FSRS states repaired"),
            Err(e) => tracing::warn!(error = ?e, "repairing FSRS states on open failed"),
        }
        self.start_rwkv();
    }

    /// Start RWKV (again) for the open collection, with this console's model
    /// choice and the kinds of RWKV its presets use now.
    fn start_rwkv(&mut self) {
        let collection = self.base.join(COLLECTION_FILE);
        let models = self.rwkv_models.clone();
        let size = self.rwkv_size;
        let single = self.rwkv_single_model;
        let Some(col) = self.col.as_mut() else {
            return;
        };
        let started = match models {
            Some(models) => crate::rwkv::start(col, &collection, &models, size, single),
            None => Err(crate::rwkv::Off::Failed("this build has no RWKV models".into())),
        };
        // RWKV scores here come only from the offline driver: while RWKV is
        // off, RWKV-Instant presets schedule with their FSRS version rather
        // than wait for scores (they wait since fork build 122).
        col.set_rwkv_instant_unavailable(started.is_err());
        self.rwkv = Some(started);
    }

    /// The presets may have changed (Deck options, a sync): RWKV starts, or
    /// starts again, when one now uses a kind of it that isn't running. (Where
    /// it can't run, that stays so until the collection is opened again.)
    fn follow_rwkv_presets(&mut self) {
        let running = match &self.rwkv {
            Some(Ok(run)) => run.presets(),
            Some(Err(crate::rwkv::Off::NotUsed)) => crate::rwkv::Presets::default(),
            _ => return,
        };
        let Some(col) = self.col.as_mut() else {
            return;
        };
        match crate::rwkv::presets(col) {
            Ok(now) if now.need_more_than(running) => self.start_rwkv(),
            Ok(_) => {}
            Err(e) => tracing::warn!(error = ?e, "RWKV: presets not read"),
        }
    }

    /// Close cleanly, making a backup if one is due. Safe to call when closed.
    fn close(&mut self) -> ApiResult {
        self.close_with(false, true)
    }

    /// Close; `force` backs up even when no backup is due, `prune` then
    /// keeps only the newest [MAX_BACKUPS].
    fn close_with(&mut self, force: bool, prune: bool) -> ApiResult {
        self.stop_optimize();
        self.optimized = None;
        self.optimize_report = None;
        self.rwkv = None;
        self.stop_media_sync();
        self.shown = None;
        self.forest = None;
        self.daily = None;
        let Some(col) = self.col.take() else {
            return Ok(json!({}));
        };
        let backups = self.base.join(BACKUP_FOLDER);
        let modified = col.sync_meta().map(|m| m.modified.0).unwrap_or(i64::MAX);
        if !force && !backup_due(&backups, modified) {
            col.close(None).map_err(|e| self.err(e))?;
            return Ok(json!({}));
        }
        // Not Collection::maybe_backup(): it reads the database file while the
        // collection is still open, which Horizon refuses. Not export_colpkg()
        // either: it writes through a temp file it keeps open (see
        // full_download). The collection is closed first, then packaged.
        col.close(Some(SchemaVersion::V18)).map_err(|e| self.err(e))?;
        remove_partial_backups(&backups);
        // Never over an existing backup (two in the same second: one taken
        // before restoring another).
        let stamp = chrono::Local::now().format("backup-%Y-%m-%d-%H.%M.%S").to_string();
        let name = std::iter::once(format!("{stamp}.colpkg"))
            .chain((2..).map(|n| format!("{stamp}-{n}.colpkg")))
            .find(|name| !backups.join(name).exists())
            .unwrap();
        match write_backup(&self.base.join(COLLECTION_FILE), &backups.join(name)) {
            Ok(()) if prune => prune_backups(&backups, MAX_BACKUPS),
            Ok(()) => {}
            Err(e) if force => return Err(ApiError::new("io", format!("backup failed: {e}"))),
            Err(e) => eprintln!("backup failed: {e}"),
        }
        Ok(json!({}))
    }

    // ----- Profiles: a collection each, with its media, backups and login -----

    /// A profile's name: the one it was given, else its folder's ("" for the
    /// first profile, which the app calls "Default").
    fn profile_name(&self, id: &str) -> String {
        self.profiles.names.get(id).cloned().unwrap_or_else(|| id.to_string())
    }

    fn save_profiles(&self) -> std::result::Result<(), ApiError> {
        let path = self.root.join(PROFILES_FILE);
        crate::files::write(&path, &serde_json::to_vec_pretty(&self.profiles).unwrap())
            .map_err(|e| ApiError::new("io", format!("{}: {e}", path.display())))
    }

    /// The `id` argument, if there is such a profile.
    fn profile_arg(&self, args: &Value) -> std::result::Result<String, ApiError> {
        let id = str_arg(args, "id")?;
        if id.is_empty() || profile_ids(&self.root).iter().any(|other| other == id) {
            Ok(id.to_string())
        } else {
            Err(ApiError::new("no_profile", format!("no such profile: {id}")))
        }
    }

    /// The `name` argument, tidied, for the profile `id` (None: a new one):
    /// not empty, and no other profile's name.
    fn profile_name_arg(&self, args: &Value, id: Option<&str>) -> std::result::Result<String, ApiError> {
        let name = str_arg(args, "name")?.split_whitespace().collect::<Vec<_>>().join(" ");
        let name: String = name.chars().take(MAX_PROFILE_NAME).collect();
        if name.is_empty() {
            return Err(ApiError::new("args", "a profile needs a name"));
        }
        let taken = std::iter::once(String::new())
            .chain(profile_ids(&self.root))
            .filter(|other| Some(other.as_str()) != id)
            .any(|other| self.profile_name(&other).to_lowercase() == name.to_lowercase());
        if taken {
            return Err(ApiError::new("exists", format!("there is already a profile called {name}")));
        }
        Ok(name)
    }

    /// `profiles`: the first profile, then the others by name, each with its
    /// AnkiWeb username (null when not logged in) and folder.
    fn list_profiles(&mut self) -> ApiResult {
        let ids = profile_ids(&self.root);
        self.profile_count = ids.len() + 1;
        let entry = |id: &str| {
            let dir = profile_dir(&self.root, id);
            json!({
                "id": id,
                "name": self.profile_name(id),
                "current": id == self.profiles.current,
                "username": saved_login(&dir).map(|l| l.username),
                "collection_exists": dir.join(COLLECTION_FILE).exists(),
                "dir": dir.to_string_lossy(),
            })
        };
        let mut others: Vec<Value> = ids.iter().map(|id| entry(id)).collect();
        others.sort_by_key(|p| p["name"].as_str().unwrap_or_default().to_lowercase());
        let mut profiles = vec![entry("")];
        profiles.extend(others);
        Ok(json!({ "current": self.profiles.current, "profiles": profiles }))
    }

    /// `add_profile {name}`: a new, empty profile; its `id`. It isn't
    /// switched to.
    fn add_profile(&mut self, args: &Value) -> ApiResult {
        let name = self.profile_name_arg(args, None)?;
        let id = new_profile_id(&self.root, &name);
        let dir = profile_dir(&self.root, &id);
        for dir in [dir.join(MEDIA_FOLDER), dir.join(BACKUP_FOLDER)] {
            std::fs::create_dir_all(&dir).map_err(|e| ApiError::new("io", format!("{}: {e}", dir.display())))?;
        }
        self.profiles.names.insert(id.clone(), name);
        self.save_profiles()?;
        self.profile_count = profile_ids(&self.root).len() + 1;
        Ok(json!({ "id": id }))
    }

    /// `rename_profile {id, name}`. The folder keeps its name.
    fn rename_profile(&mut self, args: &Value) -> ApiResult {
        let id = self.profile_arg(args)?;
        let name = self.profile_name_arg(args, Some(&id))?;
        self.profiles.names.insert(id, name);
        self.save_profiles()?;
        Ok(json!({}))
    }

    /// `delete_profile {id}`: delete a profile's folder: its collection,
    /// media and backups. Not the profile in use, nor the first one (the
    /// data folder itself).
    fn delete_profile(&mut self, args: &Value) -> ApiResult {
        let id = self.profile_arg(args)?;
        if id.is_empty() {
            return Err(ApiError::new("args", "the first profile can't be deleted"));
        }
        if id == self.profiles.current {
            return Err(ApiError::new("in_use", "switch to another profile first"));
        }
        let dir = profile_dir(&self.root, &id);
        let removed = remove_tree(&dir).map_err(|e| ApiError::new("io", format!("{}: {e}", dir.display())));
        self.profile_count = profile_ids(&self.root).len() + 1;
        removed?;
        self.profiles.names.remove(&id);
        self.save_profiles()?;
        Ok(json!({}))
    }

    /// `switch_profile {id}`: close the collection (with a backup, if due)
    /// and open that profile's; the status. If it can't be opened, the
    /// profile in use stays, open again.
    fn switch_profile(&mut self, args: &Value) -> ApiResult {
        let id = self.profile_arg(args)?;
        if id == self.profiles.current {
            return self.open();
        }
        let before = self.profiles.current.clone();
        let switched = match self.close() {
            Ok(_) => self
                .enter_profile(&id)
                .and_then(|()| self.open())
                .and_then(|_| self.save_profiles()),
            Err(e) => Err(e),
        };
        if let Err(e) = switched {
            let _ = self.close();
            let _ = self.enter_profile(&before);
            let _ = self.open();
            return Err(e);
        }
        self.status()
    }

    /// Make `id` the profile in use, while no collection is open.
    fn enter_profile(&mut self, id: &str) -> std::result::Result<(), ApiError> {
        let base = profile_dir(&self.root, id);
        for dir in [base.join(MEDIA_FOLDER), base.join(BACKUP_FOLDER)] {
            std::fs::create_dir_all(&dir).map_err(|e| ApiError::new("io", format!("{}: {e}", dir.display())))?;
        }
        self.login = saved_login(&base);
        self.base = base;
        self.profiles.current = id.to_string();
        self.synced = false;
        self.media_error = None;
        self.media_changed = false;
        Ok(())
    }

    /// `list_backups`: the profile's backups (in its "backups" folder), newest first,
    /// with a readable date.
    fn list_backups(&mut self) -> ApiResult {
        let mut names: Vec<String> = std::fs::read_dir(self.base.join(BACKUP_FOLDER))
            .into_iter()
            .flatten()
            .filter_map(|e| e.ok())
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .filter(|n| n.starts_with("backup-") && n.ends_with(".colpkg"))
            .collect();
        names.sort();
        names.reverse();
        let backups: Vec<Value> = names
            .into_iter()
            .map(|name| {
                // "backup-2026-10-18-21.58.03[-2].colpkg"
                let stamp = name.get(..26).unwrap_or_default();
                let label = chrono::NaiveDateTime::parse_from_str(stamp, "backup-%Y-%m-%d-%H.%M.%S")
                    .map(|t| t.format("%Y-%m-%d %H:%M").to_string())
                    .unwrap_or_else(|_| name.clone());
                json!({ "name": name, "label": label })
            })
            .collect();
        Ok(json!({ "backups": backups }))
    }

    /// `backup_now`: close, back up whether or not one is due, reopen.
    fn backup_now(&mut self) -> ApiResult {
        self.col()?;
        let closed = self.close_with(true, true);
        self.open()?;
        closed
    }

    /// `restore_backup {name}`: replace the collection with a backup, as
    /// Anki's "Restore from backup". The current collection is backed up
    /// first; the restored one needs a full sync (AnkiWeb can't merge an
    /// older copy), as after Anki's .colpkg import. Media is not touched.
    fn restore_backup(&mut self, args: &Value) -> ApiResult {
        let name = str_arg(args, "name")?;
        if name.contains(['/', '\\']) || !name.ends_with(".colpkg") {
            return Err(ApiError::new("args", format!("not a backup: {name}")));
        }
        let path = self.base.join(BACKUP_FOLDER).join(name);
        if !path.is_file() {
            return Err(ApiError::new("no_backup", format!("{} not found", path.display())));
        }
        self.col()?;
        // Not pruned yet: the chosen backup may be the oldest.
        self.close_with(true, false)?;
        let restored = restore_colpkg(&path, &self.base.join(COLLECTION_FILE));
        prune_backups(&self.base.join(BACKUP_FOLDER), MAX_BACKUPS);
        let reopened = self.open();
        restored.map_err(|e| self.err(e))?;
        reopened?;
        Ok(json!({}))
    }

    /// `check_database`: Anki's Check Database (fixes problems, rebuilds and
    /// optimises); its report, or "Database rebuilt and optimized."
    fn check_database(&mut self) -> ApiResult {
        use anki::services::CollectionService;
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let out = CollectionService::check_database(self.col()?).map_err(err)?;
        let message = if out.problems.is_empty() {
            tr.database_check_rebuilt().to_string()
        } else {
            out.problems.join("\n")
        };
        Ok(json!({ "message": without_bidi_isolates(&message), "problems": out.problems.len() }))
    }

    /// `deck_names`: every deck, collapsed parents' subdecks too, by name
    /// (`::` between levels): for choosing decks, as Memory Forest's do.
    fn deck_names(&mut self) -> ApiResult {
        let tr = self.tr.clone();
        let mut names = self.col()?.get_all_deck_names(false).map_err(|e| ApiError::anki(e, &tr))?;
        names.sort_by(|a, b| a.1.to_lowercase().cmp(&b.1.to_lowercase()));
        Ok(json!({ "decks": names.into_iter().map(|(id, name)| json!({ "id": id.0, "name": name })).collect::<Vec<_>>() }))
    }

    fn deck_tree(&mut self) -> ApiResult {
        let tree = self
            .col()?
            .deck_tree(Some(TimestampSecs::now()))
            .map_err(|e| ApiError::anki(e, &self.tr))?;
        let mut decks = Vec::new();
        flatten_tree(&tree, &mut decks);
        // "Studied N cards in X minutes today (Ys/card)" for the whole
        // collection, as under Anki's deck list; empty before the first
        // review of the day (Anki would say "Studied 0 cards in 0 seconds").
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let studied = !col
            .search_cards("rated:1", anki::search::SortMode::NoOrder)
            .map_err(err)?
            .is_empty();
        let studied_today = if studied {
            // On one line (Anki breaks it in two for its deck browser).
            without_bidi_isolates(&col.studied_today().map_err(err)?).replace('\n', " ")
        } else {
            String::new()
        };
        let daily = self.daily_stats()?;
        Ok(json!({
            "decks": decks,
            "studied_today": studied_today,
            // Days in a row with reviews, today included once studied.
            "streak": daily.streak_before_today + u32::from(studied),
            "streak_capped": daily.streak_before_today + 1 >= STREAK_DAYS,
            // For "~N min" next to the due count.
            "secs_per_card": daily.secs_per_card,
        }))
    }

    /// The day's DailyStats, from the cache or the review log.
    fn daily_stats(&mut self) -> std::result::Result<DailyStats, ApiError> {
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let timing = self.col()?.timing_today().map_err(err)?;
        if let Some(daily) = self.daily.filter(|d| d.day == timing.days_elapsed) {
            return Ok(daily);
        }
        let reviews = review_days(self.col()?, timing.next_day_at.0, STREAK_DAYS).map_err(err)?;
        let daily = daily_stats_from(timing.days_elapsed, &reviews);
        self.daily = Some(daily);
        Ok(daily)
    }

    fn set_collapsed(&mut self, args: &Value) -> ApiResult {
        let did = DeckId(i64_arg(args, "deck_id")?);
        let collapsed = args.get("collapsed").and_then(Value::as_bool).unwrap_or(true);
        let tr = self.tr.clone();
        collapse_quietly(self.col()?, did, collapsed).map_err(|e| ApiError::anki(e, &tr))?;
        Ok(json!({}))
    }

    /// `deck_overview {deck_id}`: Anki's overview screen: today's counts (as
    /// in the deck list), the description as HTML, and whether the deck is
    /// filtered (no options or custom study then).
    fn deck_overview(&mut self, args: &Value) -> ApiResult {
        use anki::decks::DeckKind;
        let did = DeckId(i64_arg(args, "deck_id")?);
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let deck = col
            .get_deck(did)
            .map_err(err)?
            .ok_or_else(|| ApiError::new("no_deck", "the deck no longer exists"))?;
        let tree = col.deck_tree(Some(TimestampSecs::now())).map_err(err)?;
        let node = find_deck_node(&tree, did.0);
        // Markdown descriptions are rendered by rslib; HTML ones are shown as
        // they are, as Anki's overview does.
        let description = match &deck.kind {
            DeckKind::Normal(normal) if normal.markdown_description => deck.rendered_description(),
            DeckKind::Normal(normal) => normal.description.clone(),
            // (what Anki's overview says of a filtered deck, in its words)
            DeckKind::Filtered(_) => format!(
                "{} {} {}",
                tr.studying_this_is_a_special_deck_for(),
                tr.studying_cards_will_be_automatically_returned_to(),
                tr.studying_deleting_this_deck_from_the_deck()
            ),
        };
        // All cards in the deck and its subdecks, and how many are new (as
        // AnkiDroid's overview shows).
        use anki::search::SortMode;
        let search = deck_search(&deck.human_name());
        let total_cards = col.search_cards(search.as_str(), SortMode::NoOrder).map_err(err)?.len();
        let total_new =
            col.search_cards(format!("{search} is:new").as_str(), SortMode::NoOrder).map_err(err)?.len();
        Ok(json!({
            "name": deck.human_name(),
            "total_cards": total_cards,
            "total_new": total_new,
            "new": node.map_or(0, |n| n.new_count),
            "learn": node.map_or(0, |n| n.learn_count),
            "review": node.map_or(0, |n| n.review_count),
            "description": description,
            "filtered": matches!(deck.kind, DeckKind::Filtered(_)),
        }))
    }

    /// `deck_options {deck_id}`: the deck's preset, as Anki's deck options
    /// screen shows it (its commonly changed part): preset name, how many
    /// decks use it, whether FSRS is on and whether there is custom
    /// scheduling code (both collection-wide), and the values.
    fn deck_options(&mut self, args: &Value) -> ApiResult {
        let did = DeckId(i64_arg(args, "deck_id")?);
        let tr = self.tr.clone();
        let info = self.col()?.get_deck_configs_for_update(did).map_err(|e| ApiError::anki(e, &tr))?;
        let (config, use_count) = current_preset(&info)?;
        let inner = config.config.clone().unwrap_or_default();
        // RWKV is set per preset in the desktop fork; AnkiNX keeps the setting
        // and, until it runs RWKV itself, schedules with the FSRS version.
        let rwkv = if inner.rwkv_review_instant_order_enabled {
            "instant"
        } else if inner.rwkv_review_enabled {
            "curve"
        } else {
            "off"
        };
        let limits = info.current_deck.as_ref().and_then(|d| d.limits.clone()).unwrap_or_default();
        let minimum = limits.rwkv_review_minimum.unwrap_or_default();
        // Its subdecks, for "apply to all subdecks" (shown only when it has some).
        let prefix = format!("{}::", info.current_deck.as_ref().map_or("", |d| d.name.as_str()));
        let subdecks = self
            .col()?
            .get_all_deck_names(false)
            .map_err(|e| ApiError::anki(e, &tr))?
            .iter()
            .filter(|(_, name)| name.starts_with(&prefix))
            .count();
        let mut labels = deck_option_labels(&self.tr);
        merge(&mut labels, crate::display_order::labels(&self.tr));
        merge(&mut labels, crate::easy_days::labels(&self.tr));
        merge(&mut labels, preset_labels(&self.tr));
        // The presets as the desktop's selector lists them.
        let presets: Vec<Value> = crate::presets::sorted_presets(&info)
            .into_iter()
            .map(|c| {
                let use_count = info.all_config.iter().find(|e| e.config.as_ref().is_some_and(|e| e.id == c.id));
                let use_count = use_count.map_or(0, |e| e.use_count);
                // (the desktop's entry: "Default (used by 3 decks)")
                let label = format!("{} ({})", c.name, without_bidi_isolates(&tr.deck_config_used_by_decks(use_count)));
                json!({ "id": c.id, "name": c.name, "use_count": use_count, "label": label })
            })
            .collect();
        let mut result = json!({
            "preset": config.name,
            "preset_id": config.id,
            "presets": presets,
            "remove_preset_confirm": without_bidi_isolates(&tr.deck_config_confirm_remove_name(config.name.as_str())),
            "deck_count": use_count,
            "fsrs": info.fsrs,
            "custom_scheduling": !info.card_state_customizer.is_empty(),
            "values": deck_option_values(&inner),
            "rwkv": rwkv,
            // How many parameters the preset's FSRS version has (none: the defaults).
            "fsrs_params": crate::optimize::params(&inner).len(),
            // Collection-wide, like FSRS itself.
            "fsrs_short_term_with_steps": info.fsrs_short_term_with_steps_enabled,
            "fsrs_skip_learning_queues": info.fsrs_learning_queues_disabled,
            "fsrs_health_check": info.fsrs_health_check,
            "new_cards_ignore_review_limit": info.new_cards_ignore_review_limit,
            "apply_all_parent_limits": info.apply_all_parent_limits,
            // This deck's own (not the preset's): the desktop's "Deck only"
            // desired retention, and an RWKV-Instant option.
            "deck": {
                "desired_retention": limits.desired_retention,
                "rwkv_respect_subdeck_minimums": limits.rwkv_respect_subdeck_minimums.unwrap_or(false),
                "subdecks": subdecks,
                // Its own daily limits, over the preset's.
                "new_per_day": limits.new,
                "new_per_day_today": limits.new_today.filter(|_| limits.new_today_active),
                "reviews_per_day": limits.review,
                "reviews_per_day_today": limits.review_today.filter(|_| limits.review_today_active),
                // RWKV-Instant's minimum of reviews: this deck's, and today's.
                "rwkv_minimum_reviews_per_day": minimum.deck_override,
                "rwkv_minimum_reviews_per_day_today": minimum.today_override.filter(|_| minimum.today_active == Some(true)),
            },
            // This console's (the desktop keeps them per profile, unsynced).
            "rwkv_model": {
                "size": match self.rwkv_size { crate::rwkv::ModelSize::Small => "small", crate::rwkv::ModelSize::Tiny => "tiny" },
                "single_model": self.rwkv_single_model,
            },
            // The desktop's own wording, translated as there.
            "labels": labels,
            // ... and its help for each option.
            "help": crate::deck_help::texts(&self.tr),
            // Display order's choices (values and the desktop's words).
            "choices": crate::display_order::choices(&inner, info.fsrs, &info.field_names, &self.tr),
            // Easy Days: the review fuzz ranges, by default and as saved.
            "fuzz_preview": crate::easy_days::fuzz_preview(&info),
        });
        // Easy Days' collection-wide settings (load balancer, review fuzz).
        merge(&mut result, crate::easy_days::collection_values(&info));
        Ok(result)
    }

    /// `set_deck_options {deck_id, values?, fsrs?, custom_scheduling?,
    /// fsrs_short_term_with_steps?, fsrs_skip_learning_queues?,
    /// reset_fsrs_params?}`: change some values of the deck's preset (the
    /// keys `deck_options` returns), turn FSRS on or off and/or turn custom
    /// scheduling off (`false` deletes the code, as the reset button in Anki's
    /// deck options does; it is written in Anki desktop, so it can't be turned
    /// on here), the FSRS-7 fork's collection-wide same-day options, and go
    /// back to the default parameters of the preset's FSRS version, through
    /// Anki's own update (undoable, FSRS memory states updated).
    fn set_deck_options(&mut self, args: &Value) -> ApiResult {
        use anki_proto::deck_config::UpdateDeckConfigsMode;
        let did = DeckId(i64_arg(args, "deck_id")?);
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        if args.get("apply_optimized").and_then(Value::as_bool) == Some(true) {
            // The parameters `optimize` found for this deck's preset.
            let Some((deck, config_id, outcome)) = self.optimized.take().filter(|(deck, ..)| *deck == did) else {
                return Err(ApiError::new("args", "no optimized parameters for this deck"));
            };
            let reschedule = args.get("reschedule").and_then(Value::as_bool) == Some(true);
            let saved = crate::optimize::save(self.col()?, did, config_id, &outcome, true, reschedule);
            if saved.is_err() {
                self.optimized = Some((deck, config_id, outcome));
            }
            saved.map_err(err)?;
            return Ok(json!({}));
        }
        if let Some(preset) = args.get("preset") {
            let action = preset_action(preset)?;
            let col = self.col()?;
            let info = col.get_deck_configs_for_update(did).map_err(err)?;
            let now = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_secs() as i64);
            let request =
                crate::presets::action_request(&info, did, &action, now).map_err(|e| ApiError::new("args", e))?;
            col.update_deck_configs(request).map_err(err)?;
            return Ok(json!({}));
        }
        let col = self.col()?;
        let info = col.get_deck_configs_for_update(did).map_err(err)?;
        let (config, _) = current_preset(&info)?;
        let mut config: anki::deckconfig::DeckConfig = config.clone().into();
        if let Some(values) = args.get("values").and_then(Value::as_object) {
            for (key, value) in values {
                set_deck_option(&mut config.inner, key, value)?;
            }
        }
        let fsrs = args.get("fsrs").and_then(Value::as_bool).unwrap_or(info.fsrs);
        let card_state_customizer = match args.get("custom_scheduling") {
            None => info.card_state_customizer.clone(),
            Some(Value::Bool(false)) => String::new(),
            Some(_) => return Err(ApiError::new("args", "custom scheduling can only be turned off")),
        };
        if args.get("reset_fsrs_params").and_then(Value::as_bool) == Some(true) {
            crate::optimize::params_mut(&mut config.inner).clear();
        }
        let flag = |key: &str, current: bool| match args.get(key) {
            None => Ok(current),
            Some(value) => value.as_bool().ok_or_else(|| ApiError::new("args", format!("{key} is not a boolean"))),
        };
        let short_term_with_steps = flag("fsrs_short_term_with_steps", info.fsrs_short_term_with_steps_enabled)?;
        let skip_learning_queues = flag("fsrs_skip_learning_queues", info.fsrs_learning_queues_disabled)?;
        let health_check = flag("fsrs_health_check", info.fsrs_health_check)?;
        let new_cards_ignore_review_limit = flag("new_cards_ignore_review_limit", info.new_cards_ignore_review_limit)?;
        let apply_all_parent_limits = flag("apply_all_parent_limits", info.apply_all_parent_limits)?;
        // The desktop's "Reschedule cards on change": for this save only.
        let reschedule = flag("reschedule", false)?;
        // Choosing a scheduler turns FSRS on, as the desktop's selectors do.
        let chose_scheduler = args
            .get("values")
            .and_then(Value::as_object)
            .is_some_and(|v| v.contains_key("scheduler") || v.contains_key("due_dates"));
        let mut request = crate::presets::update_request(&info, did, vec![config], UpdateDeckConfigsMode::Normal);
        request.fsrs = fsrs || chose_scheduler;
        request.card_state_customizer = card_state_customizer;
        request.fsrs_short_term_with_steps_enabled = short_term_with_steps;
        request.fsrs_learning_queues_disabled = skip_learning_queues;
        request.fsrs_health_check = health_check;
        request.fsrs_reschedule = reschedule;
        request.new_cards_ignore_review_limit = new_cards_ignore_review_limit;
        request.apply_all_parent_limits = apply_all_parent_limits;
        if let Some(deck) = args.get("deck").and_then(Value::as_object) {
            set_deck_limits(&mut request.limits, deck)?;
        }
        // Easy Days' collection-wide settings (load balancer, review fuzz).
        if let Some(args) = args.as_object() {
            crate::easy_days::set_collection(&mut request, args).map_err(|e| ApiError::new("args", e))?;
        }
        col.update_deck_configs(request).map_err(err)?;
        Ok(json!({}))
    }

    /// `card_types`: the note types and their card types, by name (Settings ›
    /// Study › Hiragana keyboard). `typing`: the card type's question asks for
    /// a typed answer ({{type:...}}) or has a text box of its own (<input>).
    fn card_types(&mut self) -> ApiResult {
        let tr = self.tr.clone();
        let mut notetypes = self.col()?.get_all_notetypes().map_err(|e| ApiError::anki(e, &tr))?;
        notetypes.sort_by_key(|nt| nt.name.to_lowercase());
        let list: Vec<Value> = notetypes
            .iter()
            .map(|nt| {
                let templates: Vec<Value> = nt
                    .templates
                    .iter()
                    .enumerate()
                    .map(|(ord, t)| {
                        let front = &t.config.q_format;
                        json!({
                            "ord": ord,
                            "name": t.name,
                            "typing": front.contains("{{type:") || front.to_lowercase().contains("<input"),
                        })
                    })
                    .collect();
                json!({ "id": nt.id.0, "name": nt.name, "templates": templates })
            })
            .collect();
        Ok(json!({ "notetypes": list }))
    }

    /// `custom_study_defaults {deck_id}`: what Anki's custom study dialog
    /// starts with: how much to extend today's limits, how many cards are
    /// available beyond them, and the deck's tags.
    fn custom_study_defaults(&mut self, args: &Value) -> ApiResult {
        let did = DeckId(i64_arg(args, "deck_id")?);
        let tr = self.tr.clone();
        let d = self.col()?.custom_study_defaults(did).map_err(|e| ApiError::anki(e, &tr))?;
        let tags: Vec<&str> = d.tags.iter().map(|t| t.name.as_str()).collect();
        Ok(json!({
            "extend_new": d.extend_new,
            "extend_review": d.extend_review,
            "available_new": d.available_new + d.available_new_in_children,
            "available_review": d.available_review + d.available_review_in_children,
            "tags": tags,
        }))
    }

    /// `custom_study {deck_id, kind, value, tags?}`, as Anki's custom study:
    /// new_limit / review_limit (cards more today), forgot / ahead / preview
    /// (days), cram_new / cram_due / cram_review / cram_all (card limit, `tags`
    /// to include). Returns the deck to study: the same one after raising a
    /// limit, else the "Custom Study Session" filtered deck.
    fn custom_study(&mut self, args: &Value) -> ApiResult {
        use anki_proto::scheduler::custom_study_request::cram::CramKind;
        use anki_proto::scheduler::custom_study_request::Cram;
        use anki_proto::scheduler::custom_study_request::Value as Study;
        use anki_proto::scheduler::CustomStudyRequest;
        let did = DeckId(i64_arg(args, "deck_id")?);
        let kind = str_arg(args, "kind")?.to_string();
        let value = i64_arg(args, "value")?;
        if !(1..=9999).contains(&value) {
            return Err(ApiError::new("args", format!("invalid value {value}")));
        }
        let tags: Vec<String> = args
            .get("tags")
            .and_then(Value::as_array)
            .map(|tags| tags.iter().filter_map(Value::as_str).map(String::from).collect())
            .unwrap_or_default();
        let cram = |kind: CramKind| {
            Study::Cram(Cram {
                kind: kind as i32,
                card_limit: value as u32,
                tags_to_include: tags.clone(),
                tags_to_exclude: vec![],
            })
        };
        let study = match kind.as_str() {
            "new_limit" => Study::NewLimitDelta(value as i32),
            "review_limit" => Study::ReviewLimitDelta(value as i32),
            "forgot" => Study::ForgotDays(value as u32),
            "ahead" => Study::ReviewAheadDays(value as u32),
            "preview" => Study::PreviewDays(value as u32),
            "cram_new" => cram(CramKind::New),
            "cram_due" => cram(CramKind::Due),
            "cram_review" => cram(CramKind::Review),
            "cram_all" => cram(CramKind::All),
            other => return Err(ApiError::new("args", format!("unknown custom study {other}"))),
        };
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let session_name = tr.custom_study_custom_study_session().to_string();
        let col = self.col()?;
        col.custom_study(CustomStudyRequest { deck_id: did.0, value: Some(study) }).map_err(err)?;
        let study_deck = if kind.ends_with("_limit") {
            did
        } else {
            col.get_deck_id(&session_name).map_err(err)?.unwrap_or(did)
        };
        let name = col.get_deck(study_deck).map_err(err)?.map(|d| d.human_name()).unwrap_or_default();
        Ok(json!({ "deck_id": study_deck.0, "name": name }))
    }

    /// `filtered_deck {deck_id, action}`: a filtered deck's actions, as Anki's
    /// overview and deck list have them. "rebuild" gathers its cards again,
    /// "empty" returns them to their decks, and "delete" returns them and
    /// removes the deck. `count`: the cards gathered, or returned. Only for
    /// filtered decks (deleting another deck would delete its cards).
    fn filtered_deck(&mut self, args: &Value) -> ApiResult {
        use anki::decks::DeckKind;
        use anki::search::SortMode;
        let did = DeckId(i64_arg(args, "deck_id")?);
        let action = str_arg(args, "action")?.to_string();
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let deck = col
            .get_deck(did)
            .map_err(err)?
            .ok_or_else(|| ApiError::new("no_deck", "the deck no longer exists"))?;
        if !matches!(deck.kind, DeckKind::Filtered(_)) {
            return Err(ApiError::new("args", "not a filtered deck"));
        }
        let name = deck.human_name();
        let held = |col: &mut anki::collection::Collection| {
            col.search_cards(deck_search(&name).as_str(), SortMode::NoOrder).map(|cards| cards.len())
        };
        let count = match action.as_str() {
            "rebuild" => col.rebuild_filtered_deck(did).map_err(err)?.output,
            "empty" => {
                let count = held(col).map_err(err)?;
                col.empty_filtered_deck(did).map_err(err)?;
                count
            }
            "delete" => {
                // (Anki keeps filtered decks leaves; a subdeck here would lose its cards)
                let prefix = format!("{name}::");
                let names = col.get_all_deck_names(false).map_err(err)?;
                if names.iter().any(|(_, n)| n.starts_with(&prefix)) {
                    return Err(ApiError::new("args", "the filtered deck has subdecks"));
                }
                let count = held(col).map_err(err)?;
                col.remove_decks_and_child_decks(&[did]).map_err(err)?;
                count
            }
            other => return Err(ApiError::new("args", format!("unknown action {other}"))),
        };
        Ok(json!({ "count": count }))
    }

    /// `stats {deck_id?}`: what the statistics screen draws, for one deck
    /// (with its subdecks) or the whole collection: today, a 31-day forecast
    /// (overdue cards counted today), reviews per day over 26 weeks, true
    /// retention, and card counts. From rslib's graph data, with the search
    /// it was made from (for a heatmap day's cards, as Anki's calendar).
    fn stats(&mut self, args: &Value) -> ApiResult {
        use anki::services::StatsService;
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let search = match args.get("deck_id").and_then(Value::as_i64) {
            Some(id) => {
                let deck = col
                    .get_deck(DeckId(id))
                    .map_err(err)?
                    .ok_or_else(|| ApiError::new("no_deck", "the deck no longer exists"))?;
                deck_search(&deck.human_name())
            }
            None => String::new(),
        };
        const HEATMAP_DAYS: i32 = 26 * 7;
        let g = col
            .graphs(anki_proto::stats::GraphsRequest { search: search.clone(), days: HEATMAP_DAYS as u32 })
            .map_err(err)?;
        // Without the bidi isolation marks Fluent puts around numbers.
        let studied_today = without_bidi_isolates(&col.studied_today().map_err(err)?);

        let today = g.today.unwrap_or_default();
        let mut forecast = vec![0u32; 31];
        for (&day, &count) in &g.future_due.unwrap_or_default().future_due {
            if day < 31 {
                forecast[day.max(0) as usize] += count;
            }
        }
        // Reviews per day, oldest first, today last.
        let mut heatmap = vec![0u32; HEATMAP_DAYS as usize];
        for (&day, r) in &g.reviews.unwrap_or_default().count {
            let index = HEATMAP_DAYS - 1 + day;
            if (0..HEATMAP_DAYS).contains(&index) {
                heatmap[index as usize] += r.learn + r.relearn + r.young + r.mature + r.filtered;
            }
        }
        let retention = g.true_retention.unwrap_or_default();
        let period = |r: Option<anki_proto::stats::graphs_response::true_retention_stats::TrueRetention>| {
            let r = r.unwrap_or_default();
            json!([r.young_passed, r.young_failed, r.mature_passed, r.mature_failed])
        };
        let counts = g.card_counts.unwrap_or_default().excluding_inactive.unwrap_or_default();
        Ok(json!({
            "search": search,
            "studied_today": studied_today,
            "today": {
                "answers": today.answer_count,
                "secs": today.answer_millis / 1000,
                "correct": today.correct_count,
                "mature": today.mature_count,
                "mature_correct": today.mature_correct,
                "learn": today.learn_count,
                "review": today.review_count,
                "relearn": today.relearn_count,
            },
            "forecast": forecast,
            "heatmap": heatmap,
            // (the days start at this hour: the heatmap's dates follow it)
            "rollover_hour": g.rollover_hour,
            // [young passed, young failed, mature passed, mature failed]
            "retention": {
                "today": period(retention.today),
                "yesterday": period(retention.yesterday),
                "week": period(retention.week),
                "month": period(retention.month),
                "year": period(retention.year),
                "all_time": period(retention.all_time),
            },
            "cards": {
                "new": counts.new_cards,
                "learn": counts.learn + counts.relearn,
                "young": counts.young,
                "mature": counts.mature,
                "suspended": counts.suspended,
                "buried": counts.buried,
            },
        }))
    }

    /// `browse {search, limit?}`: cards matching an Anki search, by sort
    /// field, for the read-only browser: id, the note's sort field as text,
    /// deck, flag and whether the card is suspended. At most `limit` (200)
    /// rows; `total` counts them all.
    fn browse(&mut self, args: &Value) -> ApiResult {
        use anki::browser_table::Column;
        use anki::search::SortMode;
        let search = args.get("search").and_then(Value::as_str).unwrap_or("").to_string();
        let limit = args.get("limit").and_then(Value::as_u64).unwrap_or(200).min(1000) as usize;
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let ids = col
            .search_cards(search.as_str(), SortMode::Builtin { column: Column::SortField, reverse: false })
            .map_err(err)?;
        let mut rows = Vec::new();
        for &cid in ids.iter().take(limit) {
            let Some(card) = col.storage.get_card(cid).map_err(err)? else { continue };
            let proto = anki_proto::cards::Card::from(card.clone());
            let Some(note) = col.storage.get_note(card.note_id()).map_err(err)? else { continue };
            let sort_idx = col
                .get_notetype(note.notetype_id)
                .map_err(err)?
                .map_or(0, |nt| nt.config.sort_field_idx as usize);
            let field = note.fields().get(sort_idx).or_else(|| note.fields().first()).cloned().unwrap_or_default();
            let text = anki::text::html_to_text_line(&field, false).into_owned();
            let deck = col.get_deck(card.deck_id()).map_err(err)?.map(|d| d.human_name()).unwrap_or_default();
            rows.push(json!({
                "card_id": cid.0,
                "text": text.chars().take(120).collect::<String>(),
                "deck": deck,
                "flag": proto.flags,
                "suspended": proto.queue == -1,
            }));
        }
        Ok(json!({ "total": ids.len(), "cards": rows }))
    }

    /// `preview_card {card_id}`: a card's answer side (with its question, as
    /// the template shows it) for the browser's preview, like next_card's:
    /// replay links, maths; the type-answer box shows the expected answer.
    fn preview_card(&mut self, args: &Value) -> ApiResult {
        let cid = CardId(i64_arg(args, "card_id")?);
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self
            .col
            .as_mut()
            .ok_or_else(|| ApiError::new("not_open", "the collection is not open"))?;
        let card = col
            .storage
            .get_card(cid)
            .map_err(err)?
            .ok_or_else(|| ApiError::new("no_card", "the card no longer exists"))?;
        let render = col.render_existing_card(cid, false, false).map_err(err)?;
        let (question, _) = extract_av_tags(render.question().into_owned(), true, &tr);
        let (answer, a_av) = extract_av_tags(render.answer().into_owned(), false, &tr);
        let (question, typing) = prepare_type_answer(col, &card, &question, &tr).map_err(err)?;
        let question = native_hints(&play_links(&question, "q")).replace(TYPED_MARKER, "");
        let mut answer = native_hints(&play_links(&answer, "a"));
        // Image Occlusion: the shapes, as next_card's.
        let mut question = match crate::occlusion::extract(&question) {
            Some(q) => q.html,
            None => question,
        };
        let mut occlusions = Value::Null;
        if let Some(a) = crate::occlusion::extract(&answer) {
            answer = a.html;
            occlusions = json!({ "answer": a.shapes });
        }
        let mut answer = compare_type_answer(col, &answer, typing.as_ref(), "").map_err(err)?;
        let night = args.get("night_mode").and_then(Value::as_bool).unwrap_or(false);
        if [&question, &answer].iter().any(|side| side.contains("\\(") || side.contains("\\[")) {
            let base = &self.root;
            let math = self
                .math
                .get_or_insert_with(|| crate::math::MathRenderer::new(base.join(MATH_CACHE)));
            question = math.render_html(&question);
            answer = math.render_html(&answer);
        }
        let mut body_class = format!("card card{}", card.template_idx() + 1);
        if night {
            body_class.push_str(" nightMode night_mode");
        }
        Ok(json!({
            // (not drawn: for the answer's scripts, which may need what the
            // question's left on the page)
            "question": question,
            "answer": answer,
            "occlusions": occlusions,
            "answer_av": av_json(&a_av),
            "css": render.css,
            "body_class": body_class,
        }))
    }

    /// `select_deck {deck_id}`: study a deck. It becomes the current deck, and
    /// a study session starts: `undo` goes no further back than this.
    fn select_deck(&mut self, args: &Value) -> ApiResult {
        let did = DeckId(i64_arg(args, "deck_id")?);
        let tr = self.tr.clone();
        self.shown = None;
        let col = self.col()?;
        col.set_current_deck(did).map_err(|e| ApiError::anki(e, &tr))?;
        col.add_custom_undo_step(SESSION_START.into());
        Ok(json!({}))
    }

    /// The next card of the current deck, fully rendered, or `{"done": true}`.
    /// `args.night_mode` only affects the returned body classes.
    fn next_card(&mut self, args: &Value) -> ApiResult {
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        // By field, not self.col(): the maths renderer is borrowed alongside.
        let col = self
            .col
            .as_mut()
            .ok_or_else(|| ApiError::new("not_open", "the collection is not open"))?;
        // A deck that uses RWKV isn't studied while its model state loads
        // (the first replay, or a rebuild after a sync brought reviews made
        // elsewhere): its cards would be ordered and scheduled with FSRS
        // meanwhile. Where RWKV can't run at all, FSRS schedules them, as the
        // fork's desktop says of clients without RWKV.
        let mut rwkv_instant = Value::Null;
        if let Some(Ok(run)) = self.rwkv.as_mut() {
            if crate::rwkv::current_deck_uses_rwkv(col).map_err(err)? {
                let status = run.status(col);
                if status["state"] == "loading" {
                    return Ok(json!({ "done": false, "rwkv_loading": status }));
                }
                // (a model state that failed to build: FSRS, as RWKV off)
                let failed = status["state"] == "failed";
                col.set_rwkv_instant_unavailable(failed);
                if !failed {
                    if let Some((precompute, approximate)) = crate::rwkv::instant_speed_options(col).map_err(err)? {
                        rwkv_instant = json!({ "precompute": precompute, "approximate": approximate });
                    }
                }
            }
        }
        let queue_started = Instant::now();
        let queued = col.get_queued_cards(1, false, false).map_err(err)?;
        // (RWKV-Instant: a queue rebuilt after an answer includes RWKV's
        // re-score, nearly all of this time)
        if let Some(instant) = rwkv_instant.as_object_mut() {
            instant.insert("queue_ms".into(), json!(queue_started.elapsed().as_millis() as u64));
        }
        let counts = json!({
            "new": queued.new_count,
            "learn": queued.learning_count,
            "review": queued.review_count,
        });
        let Some(card) = queued.cards.into_iter().next() else {
            self.shown = None;
            // What Anki's congratulations screen says.
            let info = col.congrats_info().map_err(err)?;
            let next_learn = (info.learn_remaining > 0 && info.secs_until_next_learn < 86_400)
                .then_some(info.secs_until_next_learn);
            // "Studied N cards in X minutes today (Ys/card)", as Anki shows.
            let studied_today = without_bidi_isolates(&col.studied_today().map_err(err)?);
            return Ok(json!({
                "done": true,
                "counts": counts,
                "studied_today": studied_today,
                "congrats": {
                    // Learning cards due later today, and in how many seconds.
                    "learn_remaining": info.learn_remaining,
                    "secs_until_next_learn": next_learn,
                    // More cards are due but today's limits stop them.
                    "review_limit_reached": info.review_remaining,
                    "new_limit_reached": info.new_remaining,
                    "buried": info.have_sched_buried || info.have_user_buried,
                    "filtered_deck": info.is_filtered_deck,
                },
            }));
        };

        let card_id = card.card.id();
        let note_id = card.card.note_id();
        let ord = card.card.template_idx();
        // The FSRS-7 fork can queue a card without its states (only when asked
        // to skip them, which we don't); work them out then.
        let states = match card.states.clone() {
            Some(states) => states,
            None => col.get_scheduling_states(card_id).map_err(err)?,
        };
        let proto_card = anki_proto::cards::Card::from(card.card.clone());
        let flag = proto_card.flags;
        // The home deck's "Don't play audio automatically" (filtered decks use
        // the card's original deck, as Anki does).
        let home_deck = DeckId(if proto_card.original_deck_id != 0 {
            proto_card.original_deck_id
        } else {
            proto_card.deck_id
        });
        let config = match col.get_deck(home_deck).map_err(err)?.and_then(|d| d.config_id()) {
            Some(dcid) => col.get_deck_config(dcid, true).map_err(err)?,
            None => None,
        };
        let autoplay = !config.as_ref().is_some_and(|c| c.inner.disable_autoplay);
        let skip_question = config.as_ref().is_some_and(|c| c.inner.skip_question_when_replaying_answer);
        let timing = config.as_ref().map_or(Value::Null, |c| study_timing(&c.inner));
        let marked = note_has_tag(col, note_id, "marked").map_err(err)?;
        let render = col.render_existing_card(card_id, false, false).map_err(err)?;
        let (question, q_av) = extract_av_tags(render.question().into_owned(), true, &tr);
        let (answer, a_av) = extract_av_tags(render.answer().into_owned(), false, &tr);
        let (question, typing) = prepare_type_answer(col, &card.card, &question, &tr).map_err(err)?;
        let question = native_hints(&play_links(&question, "q"));
        let mut answer = native_hints(&play_links(&answer, "a"));
        // Image Occlusion: shapes for the app to draw over the image.
        let mut question = question;
        let mut occlusions = Value::Null;
        if let Some(q) = crate::occlusion::extract(&question) {
            let a = crate::occlusion::extract(&answer);
            question = q.html;
            let (a_shapes, can_toggle) = match a {
                Some(a) => {
                    answer = a.html;
                    (a.shapes, a.can_toggle)
                }
                None => (vec![], false),
            };
            occlusions = json!({ "question": q.shapes, "answer": a_shapes, "can_toggle": can_toggle });
        }
        // Maths (\(...\), \[...\]) as images; created on the first card with maths.
        let night = args.get("night_mode").and_then(Value::as_bool).unwrap_or(false);
        if [&question, &answer].iter().any(|side| side.contains("\\(") || side.contains("\\[")) {
            let base = &self.root;
            let math = self
                .math
                .get_or_insert_with(|| crate::math::MathRenderer::new(base.join(MATH_CACHE)));
            question = math.render_html(&question);
            answer = math.render_html(&answer);
        }
        // Until something is typed, the answer compares against nothing, as in
        // Anki when Show Answer is pressed with an empty box.
        let shown_answer = compare_type_answer(col, &answer, typing.as_ref(), "").map_err(err)?;
        let buttons: Vec<String> = col
            .describe_next_states(&states)
            .map_err(err)?
            .iter()
            .map(|label| without_bidi_isolates(label))
            .collect();
        // Custom scheduling (scheduling.rs): the collection's code, and the
        // states and context it runs on, as Anki's reviewer page gets them.
        let custom_scheduling = col.get_config_string(StringKey::CardStateCustomizer);
        let scheduling = json!({
            "states": crate::scheduling::states_json(&states, &proto_card.custom_data),
            "context": crate::scheduling::context_json(&card.context),
        });

        let mut body_class = format!("card card{}", ord + 1);
        if night {
            body_class.push_str(" nightMode night_mode");
        }

        let type_answer = typing.is_some();
        // Which note type and card type this is (the app's hiragana keyboard
        // is chosen per card type).
        let notetype_id = col.storage.get_note(note_id).map_err(err)?.map_or(0, |n| n.notetype_id.0);
        self.shown = Some(Shown {
            card_id,
            states,
            custom_data: Default::default(),
            shown_at: Instant::now(),
            typing,
            answer,
        });
        Ok(json!({
            "done": false,
            "card_id": card_id.0,
            "note_id": note_id.0,
            // Flag colour (0 none, 1 red .. 7 purple) and the note's "marked" tag.
            "flag": flag,
            "marked": marked,
            // Play the side's audio when it is shown (deck option).
            "autoplay": autoplay,
            // Replay on the answer side: only the answer's audio (deck option),
            // else the question's first, as Anki.
            "skip_question_on_replay": skip_question,
            // Answer timer and auto advance (deck options; see study_timing).
            "timing": timing,
            // "New", "Learning" or "Review": which count the card belongs to.
            "queue": format!("{:?}", card.kind),
            "counts": counts,
            "question": question,
            // Image Occlusion shapes (see occlusion.rs), or null.
            "occlusions": occlusions,
            "answer": shown_answer,
            // The question has an answer box (see TYPED_MARKER); get the
            // answer side for what was typed with `type_answer`.
            "type_answer": type_answer,
            "typed_marker": TYPED_MARKER,
            "notetype_id": notetype_id,
            "template_ord": ord,
            "css": render.css,
            "body_class": body_class,
            "question_av": av_json(&q_av),
            "answer_av": av_json(&a_av),
            // Interval labels for Again, Hard, Good, Easy.
            "buttons": buttons,
            // Deck options > Advanced > Custom scheduling (JavaScript, for
            // every deck), or "". The app's page runs it on `scheduling`
            // and hands the result to `set_scheduling_states`.
            "custom_scheduling": custom_scheduling,
            "scheduling": scheduling,
            // RWKV-Instant orders this deck: its preset's "Precompute next
            // card" and "Faster, approximate queue updates", and how long the
            // queue took (`queue_ms`; the study screen offers them when RWKV
            // makes the next card slow), else null.
            "rwkv_instant": rwkv_instant,
        }))
    }

    /// `type_answer {typed}`: the answer side of the shown card, comparing what
    /// was typed with the expected answer (Anki's coloured comparison).
    fn type_answer(&mut self, args: &Value) -> ApiResult {
        let typed = args.get("typed").and_then(Value::as_str).unwrap_or("");
        let tr = self.tr.clone();
        let shown = self
            .shown
            .take()
            .ok_or_else(|| ApiError::new("no_card", "no card is being shown"))?;
        let html = self
            .col()
            .and_then(|col| {
                compare_type_answer(col, &shown.answer, shown.typing.as_ref(), typed)
                    .map_err(|e| ApiError::anki(e, &tr))
            });
        self.shown = Some(shown);
        Ok(json!({ "answer": html? }))
    }

    /// `set_scheduling_states {card_id, states}`: the shown card's states as
    /// the collection's custom scheduling code left them (next_card's
    /// "scheduling" states, changed by the app's page; see scheduling.rs).
    /// Answering uses them, with each answer's custom data, as in Anki's
    /// reviewer (set_scheduling_states). Returns the buttons' new labels.
    fn set_scheduling_states(&mut self, args: &Value) -> ApiResult {
        let card_id = CardId(i64_arg(args, "card_id")?);
        let (states, custom_data) =
            crate::scheduling::read_states(args.get("states").unwrap_or(&Value::Null))
                .map_err(|e| ApiError::new("args", e))?;
        if self.shown.as_ref().map(|shown| shown.card_id) != Some(card_id) {
            return Err(ApiError::new("no_card", "the card is no longer shown"));
        }
        let tr = self.tr.clone();
        let buttons: Vec<String> = self
            .col()?
            .describe_next_states(&states)
            .map_err(|e| ApiError::anki(e, &tr))?
            .iter()
            .map(|label| without_bidi_isolates(label))
            .collect();
        if let Some(shown) = self.shown.as_mut() {
            shown.states = states;
            shown.custom_data = custom_data;
        }
        Ok(json!({ "buttons": buttons }))
    }

    /// `answer {ease: 1..4}` for the card returned by the last `next_card`.
    fn answer(&mut self, args: &Value) -> ApiResult {
        let (rating, button) = match i64_arg(args, "ease")? {
            1 => (Rating::Again, 0),
            2 => (Rating::Hard, 1),
            3 => (Rating::Good, 2),
            4 => (Rating::Easy, 3),
            other => return Err(ApiError::new("args", format!("invalid ease {other}"))),
        };
        let shown = self
            .shown
            .take()
            .ok_or_else(|| ApiError::new("no_card", "no card is being shown"))?;
        let states = &shown.states;
        let new_state = match rating {
            Rating::Again => states.again,
            Rating::Hard => states.hard,
            Rating::Good => states.good,
            Rating::Easy => states.easy,
        };
        let mut answer = CardAnswer {
            card_id: shown.card_id,
            current_state: states.current,
            new_state,
            rating,
            answered_at: TimestampMillis::now(),
            milliseconds_taken: shown.shown_at.elapsed().as_millis().min(u32::MAX as u128) as u32,
            // Set by custom scheduling code; None keeps the card's.
            custom_data: shown.custom_data[button].clone(),
            // The FSRS-7 fork's desktop overrides (an add-on's desired
            // retention) and RWKV's predictions: none here yet.
            desired_retention_override: None,
            desired_retention_override_is_final: false,
            rwkv_s90: None,
            rwkv_retrievability: None,
            rwkv_review_kind: None,
            from_queue: true,
        };
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        // Anki tags a note "leech" (and may suspend the card) when a lapse
        // reaches the deck's threshold, and again every half threshold after
        // it; the reviewer tells the user each time, as Anki's does.
        let leech = SchedulerService::state_is_leech(col, answer.new_state.into()).map_err(err)?.val;
        // (through RWKV too: the answer goes into its model state at once)
        col.answer_card_updating_rwkv(&mut answer).map_err(err)?;
        let suspended = col
            .storage
            .get_card(shown.card_id)
            .map_err(err)?
            .map(|card| anki_proto::cards::Card::from(card).queue == -1)
            .unwrap_or(false);
        Ok(json!({ "leech": leech, "suspended": leech && suspended }))
    }

    /// `card_action {card_id, action, flag?, days?}`: the reviewer's card menu.
    /// Actions: flag (with `flag` 0-7), toggle_mark, bury_card, bury_note,
    /// suspend_card, suspend_note, unsuspend, forget, set_due_date (with `days`, as in
    /// Anki: "0" today, "3-7" a random day in that range, "5!" also sets the
    /// interval). All are undoable with `undo`.
    fn card_action(&mut self, args: &Value) -> ApiResult {
        use anki::scheduler::new::ScheduleAsNewContext;
        use anki_proto::scheduler::bury_or_suspend_cards_request::Mode;
        let cid = CardId(i64_arg(args, "card_id")?);
        let action = str_arg(args, "action")?.to_string();
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let card = col
            .storage
            .get_card(cid)
            .map_err(err)?
            .ok_or_else(|| ApiError::new("no_card", "the card no longer exists"))?;
        let nid = card.note_id();
        let mut result = json!({});
        match action.as_str() {
            "flag" => {
                let flag = i64_arg(args, "flag")?.clamp(0, 7) as u32;
                col.set_card_flag(&[cid], flag).map_err(err)?;
            }
            "toggle_mark" => {
                let marked = note_has_tag(col, nid, "marked").map_err(err)?;
                if marked {
                    col.remove_tags_from_notes(&[nid], "marked").map_err(err)?;
                } else {
                    col.add_tags_to_notes(&[nid], "marked").map_err(err)?;
                }
                result = json!({ "marked": !marked });
            }
            "bury_card" | "bury_note" | "suspend_card" | "suspend_note" => {
                let cids = if action.ends_with("_note") {
                    col.storage.all_card_ids_of_note_in_template_order(nid).map_err(err)?
                } else {
                    vec![cid]
                };
                let mode = if action.starts_with("bury") { Mode::BuryUser } else { Mode::Suspend };
                col.bury_or_suspend_cards(&cids, mode).map_err(err)?;
            }
            // The browser's toggle (also unburies).
            "unsuspend" => {
                col.unbury_or_unsuspend_cards(&[cid]).map_err(err)?;
            }
            // As Anki's reviewer: back to the end of the new queue (or its
            // old position), keeping the review and lapse counts.
            "forget" => {
                col.reschedule_cards_as_new(&[cid], true, true, false, Some(ScheduleAsNewContext::Reviewer))
                    .map_err(err)?;
            }
            "set_due_date" => {
                let days = str_arg(args, "days")?.trim().to_string();
                col.set_due_date(&[cid], &days, None).map_err(err)?;
            }
            other => return Err(ApiError::new("args", format!("unknown card action '{other}'"))),
        }
        // A card that leaves the queue is no longer the one being shown.
        if !matches!(action.as_str(), "flag" | "toggle_mark" | "unsuspend") {
            self.shown = None;
        }
        Ok(result)
    }

    /// `card_info {card_id}`: Anki's card info (stats::CardStatsResponse) as
    /// JSON; dates are Unix seconds, intervals in days.
    fn card_info(&mut self, args: &Value) -> ApiResult {
        let cid = CardId(i64_arg(args, "card_id")?);
        let tr = self.tr.clone();
        let s = self.col()?.card_stats(cid).map_err(|e| ApiError::anki(e, &tr))?;
        let revlog: Vec<Value> = s
            .revlog
            .iter()
            .map(|r| {
                json!({
                    "time": r.time,
                    // 0 learning, 1 review, 2 relearning, 3 filtered, 4 manual, 5 rescheduled
                    "kind": r.review_kind,
                    "rating": r.button_chosen,
                    "interval_secs": r.interval,
                    "ease": r.ease,
                    "taken_secs": r.taken_secs,
                })
            })
            .collect();
        Ok(json!({
            "card_id": s.card_id,
            "note_id": s.note_id,
            "deck": s.deck,
            "original_deck": s.original_deck,
            "preset": s.preset,
            "notetype": s.notetype,
            "card_type": s.card_type,
            "added": s.added,
            "first_review": s.first_review,
            "latest_review": s.latest_review,
            "due_date": s.due_date,
            "due_position": s.due_position,
            "interval": s.interval,
            "ease": s.ease,
            "reviews": s.reviews,
            "lapses": s.lapses,
            "average_secs": s.average_secs,
            "total_secs": s.total_secs,
            "stability": s.memory_state.as_ref().map(|m| m.stability),
            "difficulty": s.memory_state.as_ref().map(|m| m.difficulty),
            "retrievability": s.fsrs_retrievability,
            "revlog": revlog,
        }))
    }

    /// `undo`: undo the last change of this study session, if any. What came
    /// before it (choosing the deck, another deck's reviews) is not undone: the
    /// reviewer would carry on in that deck.
    fn undo(&mut self) -> ApiResult {
        let tr = self.tr.clone();
        self.shown = None;
        let col = self.col()?;
        match col.can_undo() {
            None => return Ok(json!({ "undone": false })),
            Some(Op::Custom(name)) if name == SESSION_START => return Ok(json!({ "undone": false })),
            Some(_) => {}
        }
        col.undo().map_err(|e| ApiError::anki(e, &tr))?;
        Ok(json!({ "undone": true }))
    }

    /// `redo`: redo what `undo` undid last, if nothing changed since.
    fn redo(&mut self) -> ApiResult {
        let tr = self.tr.clone();
        self.shown = None;
        let col = self.col()?;
        if col.can_redo().is_none() {
            return Ok(json!({ "redone": false }));
        }
        col.redo().map_err(|e| ApiError::anki(e, &tr))?;
        Ok(json!({ "redone": true }))
    }

    // ----- AnkiWeb sync (mirrors rslib/src/backend/sync.rs) -----

    /// `login {username, password, endpoint?}`: store the AnkiWeb host key.
    fn login(&mut self, args: &Value) -> ApiResult {
        let username = str_arg(args, "username")?.trim().to_string();
        let password = str_arg(args, "password")?.to_string();
        let endpoint = args
            .get("endpoint")
            .and_then(Value::as_str)
            .filter(|s| !s.is_empty())
            .map(String::from);
        let auth = self
            .runtime
            .block_on(sync_login(
                username.clone(),
                password,
                endpoint.clone(),
                self.client.clone(),
            ))
            .map_err(|e| self.err(e))?;
        let login = SavedLogin {
            username,
            hkey: auth.hkey,
            endpoint,
        };
        self.save_login(Some(login))?;
        self.status()
    }

    fn logout(&mut self) -> ApiResult {
        self.save_login(None)?;
        self.status()
    }

    fn save_login(&mut self, login: Option<SavedLogin>) -> std::result::Result<(), ApiError> {
        let path = self.base.join(SYNC_FILE);
        let io = |e: std::io::Error| ApiError::new("io", format!("{}: {e}", path.display()));
        match &login {
            Some(l) => crate::files::write(&path, &serde_json::to_vec(l).unwrap()).map_err(io)?,
            None => crate::files::remove(&path).map_err(io)?,
        }
        self.login = login;
        Ok(())
    }

    fn require_login(&self) -> std::result::Result<SavedLogin, ApiError> {
        self.login
            .clone()
            .ok_or_else(|| ApiError::new("auth", "log in to AnkiWeb first"))
    }

    /// Normal sync. Returns `required`: "none", or when the collections have
    /// diverged "full_sync" (user chooses), "full_upload" or "full_download".
    /// Media sync starts in the background unless a full sync is required.
    fn sync(&mut self) -> ApiResult {
        let mut login = self.require_login()?;
        let auth = login.auth().map_err(|e| self.err(e))?;
        self.shown = None;
        let client = self.client.clone();
        let tr = self.tr.clone();
        let col = self
            .col
            .as_mut()
            .ok_or_else(|| ApiError::new("not_open", "the collection is not open"))?;
        let output = self
            .runtime
            .block_on(col.normal_sync(auth, client))
            .map_err(|e| ApiError::anki(e, &tr))?;

        // AnkiWeb may move the account to another server.
        if let Some(endpoint) = output.new_endpoint.clone() {
            login.endpoint = Some(endpoint);
            self.save_login(Some(login))?;
        }
        let required = match output.required {
            SyncActionRequired::NoChanges | SyncActionRequired::NormalSyncRequired => "none",
            SyncActionRequired::FullSyncRequired {
                upload_ok: false, ..
            } => "full_download",
            SyncActionRequired::FullSyncRequired {
                download_ok: false, ..
            } => "full_upload",
            SyncActionRequired::FullSyncRequired { .. } => "full_sync",
        };
        self.synced = true;
        self.daily = None; // (reviews of other days may have come)
        if required == "none" {
            self.follow_rwkv_presets();
            self.start_media_sync()?;
        }
        Ok(json!({ "required": required, "server_message": output.server_message }))
    }

    /// `full_sync {upload: bool}`: replace one side with the other.
    fn full_sync(&mut self, args: &Value) -> ApiResult {
        let upload = args
            .get("upload")
            .and_then(Value::as_bool)
            .ok_or_else(|| ApiError::new("args", "missing boolean argument 'upload'"))?;
        let auth = self
            .require_login()?
            .auth()
            .map_err(|e| self.err(e))?;
        self.stop_optimize();
        self.stop_media_sync();
        self.shown = None;
        self.rwkv = None;
        let col = self
            .col
            .take()
            .ok_or_else(|| ApiError::new("not_open", "the collection is not open"))?;
        let mut builder = col.as_builder();
        let client = self.client.clone();
        let result = if upload {
            self.runtime.block_on(col.full_upload(auth, client))
        } else {
            let col_path = self.base.join(COLLECTION_FILE);
            self.runtime
                .block_on(full_download(col, &col_path, auth, client))
        };
        // Re-open regardless of the outcome, as Anki's backend does.
        self.col = Some(builder.build().map_err(|e| self.err(e))?);
        self.after_open();
        result.map_err(|e| self.err(e))?;
        self.synced = true;
        self.daily = None;
        self.start_media_sync()?;
        Ok(json!({}))
    }

    fn start_media_sync(&mut self) -> std::result::Result<(), ApiError> {
        if self.media_sync.as_ref().is_some_and(|m| !m.task.is_finished()) {
            return Ok(());
        }
        self.collect_media_sync();
        let auth = self.require_login()?.auth().map_err(|e| self.err(e))?;
        let tr = self.tr.clone();
        let start = read_media_db(&self.base.join(MEDIA_DB)).ok();
        let col = self.col()?;
        let manager = col.media().map_err(|e| ApiError::anki(e, &tr))?;
        let progress = col.new_progress_handler();
        // (not the last sync's counts: this one may move nothing, and report nothing)
        (self.progress.clear)();
        let (abort, registration) = AbortHandle::new_pair();
        let handle = self.runtime.handle().clone();
        let client = self.client.clone();
        let server_usn = Arc::new(AtomicI32::new(-1));
        let known_usn = server_usn.clone();
        let usn_error = Arc::new(Mutex::new(None));
        let failed_usn = usn_error.clone();
        let task = std::thread::spawn(move || {
            let sync = async move {
                // Without the answer, Anki asks itself (and reports the error).
                let usn = match media_server_usn(auth.clone(), client.clone()).await {
                    Ok(usn) => {
                        known_usn.store(usn.0, Ordering::Relaxed);
                        Some(usn)
                    }
                    Err(e) => {
                        if let Ok(mut error) = failed_usn.lock() {
                            *error = Some(format!("{e:?}"));
                        }
                        None
                    }
                };
                manager.sync_media(progress, auth, client, usn).await
            };
            handle
                .block_on(Abortable::new(sync, registration))
                .unwrap_or(Err(AnkiError::Interrupted))
        });
        self.media_sync = Some(MediaSync { abort, task, server_usn, usn_error, start });
        Ok(())
    }

    /// Record the result of a finished media sync, if any.
    fn collect_media_sync(&mut self) {
        if self.media_sync.as_ref().is_some_and(|m| m.task.is_finished()) {
            let sync = self.media_sync.take().unwrap();
            let joined = sync.task.join();
            // (unknown, another operation having reported since: nothing to say)
            self.media_changed = matches!(joined, Ok(Ok(()))) && self.progress.media_transfers().unwrap_or(0) > 0;
            self.media_error = match joined {
                Ok(Ok(())) | Ok(Err(AnkiError::Interrupted)) => None,
                Ok(Err(e)) => Some(e.message(&self.tr)),
                Err(_) => Some("media sync crashed".into()),
            };
        }
    }

    fn stop_media_sync(&mut self) {
        if let Some(sync) = self.media_sync.take() {
            sync.abort.abort();
            let _ = sync.task.join();
        }
    }

    /// `forest {environment, landscape, landmark, weather, time, nature?, city?}`:
    /// Memory Forest's page data for the whole collection, drawn in that
    /// scenery, with Nature "peaceful" (the default), "wild" or "merciless"
    /// (src/forest.rs); with a `city`, under its real sky (the live weather
    /// `forest_weather` fetched, and the clock). What the add-on remembers
    /// between days is kept in FOREST_STATE_FILE.
    fn forest(&mut self, args: &Value) -> ApiResult {
        let city = args.get("city").and_then(Value::as_str).map(str::trim).filter(|c| !c.is_empty());
        let weather_file = self.root.join(FOREST_WEATHER_FILE);
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0.0, |d| d.as_secs_f64());
        let look = crate::forest::Look {
            environment: str_arg(args, "environment")?.into(),
            landscape: str_arg(args, "landscape")?.into(),
            landmark: str_arg(args, "landmark")?.into(),
            weather: str_arg(args, "weather")?.into(),
            time: str_arg(args, "time")?.into(),
            real_sky: city.is_some(),
            live: city.and_then(|c| crate::weather::current(&weather_file, c, now)),
            city: city
                .and_then(|c| crate::weather::place(&weather_file, c))
                .and_then(|p| p["name"].as_str().map(str::to_string)),
            // (the scenery's key, for the year recap's record of each studied day)
            scenery: args.get("scenery").and_then(Value::as_str).map(str::to_string),
        };
        let opts = crate::forest::Options {
            nature: args.get("nature").and_then(Value::as_str).unwrap_or("peaceful").into(),
            // (what Customize changed in it: the add-on's config `nature_custom`)
            nature_custom: args.get("nature_custom").cloned().unwrap_or(Value::Null),
            // (until this session's sync has brought in what was studied elsewhere)
            settled: self.login.is_none() || self.synced,
            week_start: args.get("week_start").and_then(Value::as_i64).unwrap_or(1),
            excluded: args
                .get("excluded")
                .and_then(Value::as_array)
                .map(|a| a.iter().filter_map(Value::as_i64).collect())
                .unwrap_or_default(),
            ignore_before: args.get("ignore_before").and_then(Value::as_str).filter(|d| !d.is_empty()).map(str::to_string),
            keep_earlier_trees: args.get("keep_earlier_trees").and_then(Value::as_bool).unwrap_or(false),
            keep_suspended: args.get("keep_suspended").and_then(Value::as_bool).unwrap_or(true),
        };
        let tr = self.tr.clone();
        let err = |e| ApiError::anki(e, &tr);
        let col = self.col()?;
        let at = crate::forest::now(col).map_err(err)?;
        // Worked out again only when something it is grown from changed. First the quick check
        // (the collection's modification time: nothing saved since, the same forest); when that
        // moved, what the forest is grown from (forest::key: three tables read), as choosing or
        // folding a deck moves it too.
        let options = format!(
            "{} {} {} {:?} {:?} {} {}",
            opts.nature,
            opts.nature_custom,
            opts.settled,
            opts.excluded,
            opts.ignore_before,
            opts.keep_earlier_trees,
            opts.keep_suspended
        );
        let quick_key = |col: &Collection| -> std::result::Result<String, ApiError> {
            let modified = crate::forest::modified(col).map_err(|e| ApiError::anki(e, &tr))?;
            Ok(format!("{} {} {} {} {} {} {options} | {modified}", at.cutoff, look.environment,
                       look.landscape, look.landmark, look.weather, look.time))
        };
        let full_key = |col: &Collection| -> std::result::Result<String, ApiError> {
            Ok(format!("{} {options}", crate::forest::key(col, at, &look).map_err(|e| ApiError::anki(e, &tr))?))
        };
        let quick = quick_key(col)?;
        let mut kept = self.forest.as_ref().is_some_and(|f| f.quick == quick);
        if !kept {
            let full = full_key(self.col()?)?;
            if let Some(f) = self.forest.as_mut().filter(|f| f.full == full) {
                f.quick = quick;
                kept = true;
            }
        }
        if kept {
            // (the sky moves on with the clock and the weather: the rest is the same)
            let mut page = self.forest.as_ref().unwrap().page.clone();
            page["mood"] = crate::forest::mood(&look, at.now);
            return Ok(page);
        }
        let before = self.forest_memory();
        let mut memory = before.clone();
        let page = crate::forest::page(self.col()?, at, &look, &opts, &mut memory).map_err(err)?;
        if memory != before {
            self.save_forest_memory(&memory)?;
        }
        // (the keys as they are now, after the page)
        let col = self.col()?;
        self.forest = Some(ForestCache { quick: quick_key(col)?, full: full_key(col)?, page: page.clone() });
        Ok(page)
    }

    /// `forest_seen {key}`: the asteroid's strike of `key` (the page's
    /// `strike.seen`) has played on the forest, and isn't played again.
    fn forest_seen(&mut self, args: &Value) -> ApiResult {
        let key = str_arg(args, "key")?.to_string();
        let tr = self.tr.clone();
        let today = self.col()?.timing_today().map_err(|e| ApiError::anki(e, &tr))?.days_elapsed as i64;
        let mut memory = self.forest_memory();
        crate::forest::mark_strike_seen(&mut memory, &key, today);
        self.save_forest_memory(&memory)?;
        self.forest = None; // (the page said it was fresh)
        Ok(json!({}))
    }

    /// `forest_recap {year, how, early}`: the year's recap card answered, "opened" or
    /// "dismissed" (the page's `recap.early` with it): it isn't offered again as a card.
    fn forest_recap(&mut self, args: &Value) -> ApiResult {
        let year = i64_arg(args, "year")?;
        let how = str_arg(args, "how")?.to_string();
        let early = args.get("early").and_then(Value::as_bool).unwrap_or(false);
        let mut memory = self.forest_memory();
        crate::forest::answer_recap(&mut memory, year, &how, early);
        self.save_forest_memory(&memory)?;
        // The page's `recap.entry` is all that changed: set in the page kept, rather than the
        // whole forest worked out again (seconds on the console, just as the deck list is used).
        if let Some(recap) = self.forest.as_mut().map(|f| &mut f.page["recap"]) {
            if recap["year"].as_i64() == Some(year) {
                let page_early = recap["early"].as_bool().unwrap_or(false);
                recap["entry"] = json!(crate::forest::recap_entry(&memory, year, page_early));
            }
        }
        Ok(json!({}))
    }

    /// What Memory Forest remembers between days (FOREST_STATE_FILE).
    fn forest_memory(&self) -> Value {
        crate::files::read_json(&self.base.join(FOREST_STATE_FILE)).unwrap_or_else(|| json!({}))
    }

    fn save_forest_memory(&self, memory: &Value) -> std::result::Result<(), ApiError> {
        let path = self.base.join(FOREST_STATE_FILE);
        crate::files::write(&path, &serde_json::to_vec_pretty(memory).unwrap())
            .map_err(|e| ApiError::new("io", format!("{}: {e}", path.display())))
    }

    fn media_sync_status(&mut self) -> ApiResult {
        self.collect_media_sync();
        Ok(json!({
            "active": self.media_sync.is_some(),
            "error": self.media_error.take(),
            // Files came or went: worth a notice (most syncs move none).
            "changed": std::mem::take(&mut self.media_changed),
        }))
    }

    /// `media_sync_progress`: `files` (on this console), and while a media
    /// sync runs `moving` (it has files to move, not only to check) and
    /// `percent`, how much of AnkiWeb's media history it has gone through
    /// (null until known). AnkiWeb doesn't say how many files there will be,
    /// only where its history ends.
    fn media_sync_progress(&mut self) -> ApiResult {
        self.collect_media_sync();
        let Some(sync) = self.media_sync.as_ref() else {
            let files = read_media_db(&self.base.join(MEDIA_DB)).ok().map(|(files, _)| files);
            return Ok(json!({ "active": false, "files": files, "percent": null }));
        };
        // While it runs: where it started plus what it has downloaded since
        // (Anki reports downloads; files already here count as nothing).
        let server_usn = Some(sync.server_usn.load(Ordering::Relaxed)).filter(|usn| *usn > 0);
        let (added, removed) = self.progress.media_downloads().unwrap_or((0, 0));
        let files = sync.start.map(|(files, _)| (files + added - removed).max(0));
        let percent = match (sync.start, server_usn) {
            (Some((_, usn)), Some(server)) => {
                let done = usn.max(0) as i64 + added + removed;
                Some((done * 100 / server as i64).clamp(0, 99))
            }
            _ => None,
        };
        let usn_error = sync.usn_error.lock().ok().and_then(|e| e.clone());
        // Files to move: AnkiWeb's media history goes further than this console's, or some have
        // moved already (uploads too). Most syncs only check, and move none.
        let behind = matches!((sync.start, server_usn), (Some((_, usn)), Some(server)) if server > usn);
        let moving = behind || self.progress.media_transfers().unwrap_or(0) > 0;
        Ok(json!({
            "active": true,
            "moving": moving,
            "files": files,
            "percent": percent,
            "usn_error": usn_error,
        }))
    }

    /// `optimize {deck_id}`: optimize the FSRS parameters of the deck's
    /// preset in the background, as the FSRS-7 fork's deck options do (see
    /// src/optimize.rs); `optimize_status` follows it, `optimize_cancel`
    /// stops it. Meanwhile the collection is busy (kind "busy"). Not while
    /// the media sync runs (kind "media_sync"): both report through the
    /// collection's one progress, so stopping one could stop the other.
    fn optimize(&mut self, args: &Value) -> ApiResult {
        use std::sync::atomic::AtomicBool;
        use std::sync::atomic::AtomicU8;
        let did = DeckId(i64_arg(args, "deck_id")?);
        self.collect_media_sync();
        if self.media_sync.is_some() {
            return Err(ApiError::new("media_sync", "wait for the media sync to finish"));
        }
        let tr = self.tr.clone();
        let info = self.col()?.get_deck_configs_for_update(did).map_err(|e| ApiError::anki(e, &tr))?;
        let (config, _) = current_preset(&info)?;
        let config: anki::deckconfig::DeckConfig = config.clone().into();
        let calibrate = args.get("calibrate_dynamic_retention").and_then(Value::as_bool) == Some(true);
        let job = crate::optimize::job(did, &config, info.fsrs_health_check, calibrate);
        let mut col = self.col.take().expect("checked by col()");
        self.optimized = None;
        self.optimize_report = None;
        let stage = Arc::new(AtomicU8::new(crate::optimize::OPTIMIZING));
        let cancelled = Arc::new(AtomicBool::new(false));
        let (at, stop) = (stage.clone(), cancelled.clone());
        let spawned = std::thread::Builder::new()
            .name("optimize".into())
            // (training runs here; the desktop runs it on an 8 MB thread too)
            .stack_size(8 << 20)
            .spawn(move || {
                let result = crate::optimize::run(&mut col, &job, &at, &stop);
                (col, result)
            });
        match spawned {
            Ok(task) => {
                self.optimizing = Some(Optimizing { task, deck_id: did, config_id: config.id, stage, cancelled });
                Ok(json!({}))
            }
            Err(e) => {
                // The collection went with the closure (closed): open it again.
                self.col = Some(self.builder().build().map_err(|e| self.err(e))?);
                Err(ApiError::new("backend", format!("could not start the optimizer: {e}")))
            }
        }
    }

    /// `optimize_status`: while an optimization runs, `active` and
    /// `progress` (Anki's text: "42.0% of 1200 reviews", "Checking for
    /// improvement..."; empty before it is known). Once it has ended, once:
    /// `result` with `outcome` "changed" (with `current` and `optimized`, the
    /// fit of each, `note` and `health`: apply with `set_deck_options
    /// {apply_optimized}`), "optimal" or "no_reviews" (with `message`),
    /// "cancelled", or "error" (with `message`).
    fn optimize_status(&mut self) -> ApiResult {
        use crate::optimize::CHECKING;
        use crate::optimize::OPTIMIZING;
        self.collect_optimize();
        let Some(run) = &self.optimizing else {
            return Ok(json!({ "active": false, "result": self.optimize_report.take() }));
        };
        if run.cancelled.load(Ordering::Relaxed) {
            // (again: Anki clears the request when the optimizer starts)
            (self.progress.abort)();
            return Ok(json!({ "active": true, "cancelling": true, "progress": "" }));
        }
        let tr = &self.tr;
        let checking = || tr.deck_config_checking_for_improvement().to_string();
        let progress = match run.stage.load(Ordering::Relaxed) {
            CHECKING => checking(),
            OPTIMIZING => match self.progress.optimizing() {
                Some((current, total, reviews, calibrating)) if total > 0 => {
                    let pct = format!("{:.1}", current as f64 * 100.0 / total as f64);
                    if calibrating {
                        // (the desktop's "Compute ADR values", in English only)
                        format!("{pct}%")
                    } else if current >= total {
                        checking()
                    } else {
                        tr.deck_config_percent_of_reviews(reviews, pct).to_string()
                    }
                }
                _ => String::new(),
            },
            _ => String::new(),
        };
        Ok(json!({ "active": true, "progress": without_bidi_isolates(&progress) }))
    }

    /// `rwkv_status`: RWKV for the open collection (src/rwkv.rs), with this
    /// process's memory (`memory`: used, total, in MB). `state`: "closed",
    /// "off" (`reason` "not_used", "memory" with `need_mb` and `free_mb`, or
    /// "failed" with `error`: RWKV presets are scheduled with FSRS),
    /// "loading" (`done` of `total` reviews replayed; total 0 while reading
    /// the state file), "ready" (`reviews`, `secs` it took), or "failed".
    fn rwkv_status(&mut self) -> ApiResult {
        use crate::rwkv::Off;
        let memory = crate::sysinfo::memory()
            .map(|m| json!({ "used_mb": crate::sysinfo::mb(m.used), "total_mb": crate::sysinfo::mb(m.total) }));
        let mut status = match self.rwkv.take() {
            None => json!({ "state": "closed" }),
            Some(Err(off)) => {
                let status = match &off {
                    Off::NotUsed => json!({ "state": "off", "reason": "not_used" }),
                    Off::Memory { need, free } => json!({
                        "state": "off",
                        "reason": "memory",
                        "need_mb": crate::sysinfo::mb(*need),
                        "free_mb": crate::sysinfo::mb(*free),
                    }),
                    Off::Failed(error) => json!({ "state": "off", "reason": "failed", "error": error }),
                };
                self.rwkv = Some(Err(off));
                status
            }
            Some(Ok(mut run)) => {
                let status = match self.col() {
                    Ok(col) => run.status(col),
                    Err(e) => {
                        self.rwkv = Some(Ok(run));
                        return Err(e);
                    }
                };
                self.rwkv = Some(Ok(run));
                status
            }
        };
        status["memory"] = memory.unwrap_or(Value::Null);
        Ok(status)
    }

    /// `rwkv_set_model {size?, single_model?}`: this console's RWKV model
    /// choice (Deck options > RWKV > Advanced, as the desktop's profile
    /// setting): `size` "small" (the default) or "tiny", `single_model` the
    /// desktop's "one model for both schedulers". Applied at once: the model
    /// state is rebuilt for the new models (the state file is per model: a
    /// full replay), and decks that use RWKV wait for it.
    fn rwkv_set_model(&mut self, args: &Value) -> ApiResult {
        let size = match args.get("size") {
            None => self.rwkv_size,
            Some(value) => crate::rwkv::ModelSize::parse(
                value.as_str().ok_or_else(|| ApiError::new("args", "size is not a string"))?,
            ),
        };
        let single = match args.get("single_model") {
            None => self.rwkv_single_model,
            Some(value) => value.as_bool().ok_or_else(|| ApiError::new("args", "single_model is not a boolean"))?,
        };
        if size == self.rwkv_size && single == self.rwkv_single_model {
            return Ok(json!({ "changed": false }));
        }
        self.collect_optimize();
        if self.optimizing.is_some() {
            self.col()?; // (busy: nothing changed yet)
        }
        self.rwkv_size = size;
        self.rwkv_single_model = single;
        tracing::info!(model_size = ?size, single_model = single, "RWKV: model changed");
        if self.col.is_none() {
            return Ok(json!({ "changed": true })); // (applied when it opens)
        }
        self.start_rwkv();
        Ok(json!({ "changed": true }))
    }

    /// `rwkv_refresh`: the background half of the desktop's "Precompute next
    /// card" (on by default): an answer that made the RWKV-Instant queue due
    /// for re-scoring left it as it was, so the next card came at once; the
    /// study screen calls this once that card is shown. `refreshed`: whether
    /// there was a re-scoring to do; `ms`, how long it took.
    fn rwkv_refresh(&mut self) -> ApiResult {
        if !matches!(self.rwkv, Some(Ok(_))) {
            return Ok(json!({ "refreshed": false }));
        }
        let tr = self.tr.clone();
        let started = Instant::now();
        let _boost = crate::boost::hold();
        let refreshed = self.col()?.rwkv_offline_refresh_pending_queue().map_err(|e| ApiError::anki(e, &tr))?;
        let ms = started.elapsed().as_millis() as u64;
        if refreshed {
            tracing::info!(ms, memory = %crate::sysinfo::memory_text(), "RWKV: queue re-scored after the card was shown");
        }
        Ok(json!({ "refreshed": refreshed, "ms": ms }))
    }

    /// `optimize_cancel`: stop the optimization running, if any; it ends as
    /// "cancelled" (at the optimizer's next progress update).
    fn optimize_cancel(&mut self) -> ApiResult {
        if let Some(run) = &self.optimizing {
            run.cancelled.store(true, Ordering::Relaxed);
            (self.progress.abort)();
        }
        Ok(json!({}))
    }

    /// If the optimization has ended: the collection back, and its report.
    fn collect_optimize(&mut self) {
        if !self.optimizing.as_ref().is_some_and(|run| run.task.is_finished()) {
            return;
        }
        let run = self.optimizing.take().unwrap();
        let cancelled = run.cancelled.load(Ordering::Relaxed);
        let result = match run.task.join() {
            Ok((col, result)) => {
                self.col = Some(col);
                result
            }
            Err(_) => {
                // (a panic, on the host: the console aborts) The collection
                // was dropped with the thread: open it again.
                self.col = self.builder().build().ok();
                self.optimize_report = Some(json!({ "outcome": "error", "message": "the optimizer crashed" }));
                return;
            }
        };
        let tr = &self.tr;
        let text = |s: std::borrow::Cow<str>| without_bidi_isolates(&s);
        let fit = |fit: Option<crate::optimize::Fit>| {
            fit.map(|f| json!({ "log_loss": format!("{:.4}", f.log_loss), "rmse": format!("{:.2}%", f.rmse_bins * 100.0) }))
        };
        let report = match result {
            Err(_) if cancelled => json!({ "outcome": "cancelled" }),
            Err(AnkiError::Interrupted) => json!({ "outcome": "cancelled" }),
            Err(e) => json!({ "outcome": "error", "message": without_bidi_isolates(&e.message(tr)) }),
            Ok(outcome) if outcome.response.fsrs_items == 0 => {
                json!({ "outcome": "no_reviews", "message": text(tr.deck_config_fsrs_params_no_reviews()) })
            }
            Ok(outcome) if !outcome.changed => {
                json!({ "outcome": "optimal", "message": text(tr.deck_config_fsrs_params_optimal()) })
            }
            Ok(outcome) => {
                // (the fork shows only a good fit after optimizing)
                let health = (outcome.response.health_check_passed == Some(true))
                    .then(|| text(tr.deck_config_fsrs_good_fit()));
                let report = json!({
                    "outcome": "changed",
                    "reviews": outcome.response.fsrs_items,
                    "current": fit(outcome.current),
                    "optimized": fit(outcome.optimized),
                    "note": text(tr.deck_config_smaller_is_better()),
                    "health": health,
                });
                self.optimized = Some((run.deck_id, run.config_id, outcome));
                report
            }
        };
        self.optimize_report = Some(report);
    }

    /// Stop an optimization and wait for it (closing, full sync).
    fn stop_optimize(&mut self) {
        let Some(run) = self.optimizing.take() else {
            return;
        };
        run.cancelled.store(true, Ordering::Relaxed);
        while !run.task.is_finished() {
            (self.progress.abort)();
            std::thread::sleep(std::time::Duration::from_millis(50));
        }
        match run.task.join() {
            Ok((col, _)) => self.col = Some(col),
            Err(_) => self.col = self.builder().build().ok(),
        }
    }
}

/// Back up when the collection changed after the newest backup, and that
/// backup is at least [BACKUP_INTERVAL_SECS] old (Anki's default interval).
fn backup_due(backups: &std::path::Path, modified_ms: i64) -> bool {
    let newest = std::fs::read_dir(backups)
        .into_iter()
        .flatten()
        .filter_map(|e| e.ok())
        .filter(|e| e.file_name().to_string_lossy().ends_with(".colpkg"))
        .filter_map(|e| e.metadata().ok()?.modified().ok())
        .max();
    let Some(newest) = newest else {
        return true;
    };
    let newest_ms = newest
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0);
    let age_secs = newest.elapsed().map(|d| d.as_secs()).unwrap_or(u64::MAX);
    modified_ms > newest_ms && age_secs >= BACKUP_INTERVAL_SECS
}

/// Package the closed collection at `col_path` as a .colpkg, like Anki's
/// backups and "Export collection" without media
/// (rslib/src/import_export/package/colpkg/export.rs): "meta" (format version),
/// "collection.anki21b" (the database, zstd-compressed) and "media" (an empty
/// list). Anki also adds a stub collection.anki2 that only tells pre-2.1.50
/// versions the file is too new; its importer doesn't read it, so it's left out.
/// Written to a ".part" file, closed, then renamed, so a cut-off backup is never
/// mistaken for a complete one.
fn write_backup(col_path: &Path, out_path: &Path) -> std::io::Result<()> {
    use anki_proto::import_export::package_metadata::Version;
    use anki_proto::import_export::MediaEntries;
    use anki_proto::import_export::PackageMetadata;
    use prost::Message;
    use zip::write::SimpleFileOptions;
    use zip::CompressionMethod;

    let part = out_path.with_extension("colpkg.part");
    let result = (|| {
        let stored = SimpleFileOptions::default().compression_method(CompressionMethod::Stored);
        let mut zip = zip::ZipWriter::new(std::fs::File::create(&part)?);
        zip.start_file("meta", stored)?;
        zip.write_all(&PackageMetadata { version: Version::Latest as i32 }.encode_to_vec())?;
        zip.start_file("collection.anki21b", stored)?;
        let mut encoder = zstd::Encoder::new(&mut zip, 0)?;
        std::io::copy(&mut std::fs::File::open(col_path)?, &mut encoder)?;
        encoder.finish()?;
        zip.start_file("media", stored)?;
        zip.write_all(&zstd::encode_all(&MediaEntries::default().encode_to_vec()[..], 0)?)?;
        let file = zip.finish()?;
        file.sync_all()
    })();
    match result {
        Ok(()) => std::fs::rename(&part, out_path),
        Err(e) => {
            let _ = std::fs::remove_file(&part);
            Err(e)
        }
    }
}

/// Keep the `keep` newest backups (names sort by timestamp).
fn prune_backups(backups: &std::path::Path, keep: usize) {
    let mut names: Vec<_> = std::fs::read_dir(backups)
        .into_iter()
        .flatten()
        .filter_map(|e| e.ok())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.starts_with("backup-") && n.ends_with(".colpkg"))
        .collect();
    names.sort();
    let excess = names.len().saturating_sub(keep);
    for name in &names[..excess] {
        let _ = std::fs::remove_file(backups.join(name));
    }
}

/// Remove what backups cut off while being written left (none is being written).
fn remove_partial_backups(backups: &std::path::Path) {
    for entry in std::fs::read_dir(backups).into_iter().flatten().flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        if name.starts_with("backup-") && name.ends_with(".colpkg.part") {
            let _ = std::fs::remove_file(entry.path());
        }
    }
}

/// Fluent wraps placeables in Unicode bidi isolation marks (U+2068..U+2069),
/// which Anki's own UIs strip; the Switch fonts would draw them as boxes.
pub(crate) fn without_bidi_isolates(text: &str) -> String {
    text.chars()
        .filter(|c| !matches!(c, '\u{2066}'..='\u{2069}'))
        .collect()
}

/// Depth-first list of decks below the (unnamed) root, skipping the children
/// of collapsed decks.
// ----- Deck options -----

type DeckConfigInner = anki::deckconfig::DeckConfigInner;

/// The deck's preset and how many decks use it.
fn current_preset(
    info: &anki_proto::deck_config::DeckConfigsForUpdate,
) -> std::result::Result<(&anki_proto::deck_config::DeckConfig, u32), ApiError> {
    let id = info.current_deck.as_ref().map(|d| d.config_id).unwrap_or_default();
    info.all_config
        .iter()
        .find_map(|c| c.config.as_ref().filter(|c| c.id == id).map(|config| (config, c.use_count)))
        .ok_or_else(|| ApiError::new("no_deck", "the deck has no options preset"))
}

/// The deck options the reviewer needs while studying: the answer timer and
/// auto advance (which the user turns on per session, as in Anki).
fn study_timing(c: &DeckConfigInner) -> Value {
    json!({
        "show_timer": c.show_timer,
        "stop_timer_on_answer": c.stop_timer_on_answer,
        "cap_answer_secs": c.cap_answer_time_to_secs,
        "question_secs": c.seconds_to_show_question,
        "answer_secs": c.seconds_to_show_answer,
        "wait_for_audio": c.wait_for_audio,
        "question_action": question_action_name(c.question_action),
        "answer_action": answer_action_name(c.answer_action),
    })
}

fn question_action_name(action: i32) -> &'static str {
    use anki_proto::deck_config::deck_config::config::QuestionAction;
    if action == QuestionAction::ShowReminder as i32 {
        "reminder"
    } else {
        "show_answer"
    }
}

fn answer_action_name(action: i32) -> &'static str {
    use anki_proto::deck_config::deck_config::config::AnswerAction;
    match AnswerAction::try_from(action).unwrap_or(AnswerAction::BuryCard) {
        AnswerAction::BuryCard => "bury",
        AnswerAction::AnswerAgain => "again",
        AnswerAction::AnswerGood => "good",
        AnswerAction::AnswerHard => "hard",
        AnswerAction::ShowReminder => "reminder",
    }
}

/// `set_deck_options`' `preset`: {"select": id}, {"add": name},
/// {"clone": name}, {"rename": name}, {"remove": true} or
/// {"apply_to_subdecks": true}.
fn preset_action(preset: &Value) -> std::result::Result<crate::presets::PresetAction, ApiError> {
    use crate::presets::PresetAction;
    let bad = || ApiError::new("args", format!("invalid preset action: {preset}"));
    let object = preset.as_object().filter(|o| o.len() == 1).ok_or_else(bad)?;
    let (key, value) = object.iter().next().unwrap();
    let name = || value.as_str().map(String::from).ok_or_else(bad);
    Ok(match key.as_str() {
        "select" => PresetAction::Select(value.as_i64().ok_or_else(bad)?),
        "add" => PresetAction::Add(name()?),
        "clone" => PresetAction::Clone(name()?),
        "rename" => PresetAction::Rename(name()?),
        "remove" if value == &Value::Bool(true) => PresetAction::Remove,
        "apply_to_subdecks" if value == &Value::Bool(true) => PresetAction::ApplyToSubdecks,
        _ => return Err(bad()),
    })
}

/// The deck's own options (`set_deck_options`'s `deck`): "desired_retention"
/// (the desktop's "Deck only" tab; null: the preset's), and RWKV-Instant's
/// "rwkv_respect_subdeck_minimums", with
/// "rwkv_apply_respect_subdeck_minimums_to_children" (once, on this save).
fn set_deck_limits(
    limits: &mut anki_proto::deck_config::deck_configs_for_update::current_deck::Limits,
    deck: &serde_json::Map<String, Value>,
) -> std::result::Result<(), ApiError> {
    for (key, value) in deck {
        let bad = || ApiError::new("args", format!("invalid value for {key}: {value}"));
        let limit = || match value {
            Value::Null => Ok(None),
            _ => value.as_u64().filter(|&n| n <= 9999).map(|n| Some(n as u32)).ok_or_else(bad),
        };
        match key.as_str() {
            // (as the desktop's "This deck" and "Today only" tabs save them)
            "new_per_day" => limits.new = limit()?,
            "new_per_day_today" => limits.new_today = limit()?,
            "reviews_per_day" => limits.review = limit()?,
            "reviews_per_day_today" => limits.review_today = limit()?,
            "desired_retention" => {
                limits.desired_retention = match value {
                    Value::Null => None,
                    _ => Some(
                        value.as_f64().map(|r| r as f32).filter(|r| (0.7..=0.99).contains(r)).ok_or_else(bad)?,
                    ),
                }
            }
            "rwkv_respect_subdeck_minimums" => {
                limits.rwkv_respect_subdeck_minimums = Some(value.as_bool().ok_or_else(bad)?)
            }
            "rwkv_apply_respect_subdeck_minimums_to_children" => {
                limits.rwkv_apply_respect_subdeck_minimums_to_children = value.as_bool().ok_or_else(bad)?
            }
            "rwkv_minimum_reviews_per_day" | "rwkv_minimum_reviews_per_day_today" => {
                let number = limit()?;
                let minimum = limits.rwkv_review_minimum.get_or_insert_with(Default::default);
                if key == "rwkv_minimum_reviews_per_day" {
                    minimum.deck_override = number;
                } else {
                    minimum.today_override = number;
                    minimum.today_active = Some(number.is_some());
                }
            }
            _ => return Err(ApiError::new("args", format!("unknown deck option {key}"))),
        }
    }
    Ok(())
}

/// The desktop deck options' wording for what AnkiNX shows, from the fork's
/// translations (so it reads as on the desktop, in the same languages).
fn deck_option_labels(tr: &I18n) -> Value {
    let s = |text: std::borrow::Cow<str>| without_bidi_isolates(&text);
    json!({
        "scheduler": "Scheduler",
        "enable_fsrs": s(tr.deck_config_scheduler_enable_fsrs()),
        "scheduler_disabled": s(tr.deck_config_scheduler_disabled()),
        "review_scheduler": s(tr.deck_config_scheduler_review()),
        "due_dates": s(tr.deck_config_scheduler_due_dates()),
        "due_dates_description": s(tr.deck_config_scheduler_due_dates_description()),
        "recommended": s(tr.deck_config_rwkv_recommended()),
        "desired_retention": s(tr.deck_config_desired_retention()),
        "shared_preset": s(tr.deck_config_shared_preset()),
        "deck_only": s(tr.deck_config_deck_only()),
        "rwkv_instant_subtitle": s(tr.deck_config_rwkv_instant_subtitle()),
        "rwkv_instant_description": s(tr.deck_config_rwkv_instant_description()),
        "rwkv_curve_subtitle": s(tr.deck_config_rwkv_curve_subtitle()),
        "rwkv_curve_description": s(tr.deck_config_rwkv_curve_description()),
        "rwkv_minimum_reviews_per_day": s(tr.deck_config_rwkv_review_minimum_reviews_per_day()),
        "rwkv_new_cards_ignore_minimum": s(tr.deck_config_rwkv_review_new_cards_ignore_minimum_reviews()),
        "rwkv_respect_subdeck_minimums": s(tr.deck_config_rwkv_review_respect_subdeck_minimums()),
        "rwkv_apply_respect_subdeck_minimums_to_children": s(tr.deck_config_rwkv_apply_respect_subdeck_minimums_to_children()),
        "rwkv_same_day_repeats": "Same-Day Repeats",
        "rwkv_repeat_spacing": s(tr.deck_config_rwkv_repeat_spacing_title()),
        "rwkv_min_intervening_reviews": s(tr.deck_config_rwkv_review_min_intervening_reviews()),
        "rwkv_min_elapsed_secs": s(tr.deck_config_rwkv_review_min_elapsed_secs()),
        "rwkv_enforce_grade_order": s(tr.deck_config_rwkv_review_enforce_grade_order()),
        "advanced": s(tr.deck_config_advanced_title()),
        "rwkv_model": s(tr.deck_config_rwkv_model()),
        "rwkv_model_small": s(tr.deck_config_rwkv_model_small()),
        "rwkv_model_tiny": s(tr.deck_config_rwkv_model_tiny()),
        "rwkv_single_model": s(tr.deck_config_rwkv_single_model()),
        "rwkv_single_model_explanation": s(tr.deck_config_rwkv_single_model_explanation()),
        "rwkv_precompute_next_card": s(tr.deck_config_rwkv_review_precompute_next_card()),
        "rwkv_candidate_refresh": s(tr.deck_config_rwkv_review_candidate_refresh()),
        "rwkv_refresh_interval": s(tr.deck_config_rwkv_review_refresh_interval()),
        "fsrs_params": s(tr.deck_config_weights()),
        "optimize": s(tr.deck_config_optimize_button()),
        "fsrs_minimum_interval": s(tr.scheduling_minimum_interval()),
        "reschedule": s(tr.deck_config_reschedule_cards_on_change()),
        "reschedule_warning": s(tr.deck_config_reschedule_cards_warning()),
        "health_check": s(tr.deck_config_slow_suffix(tr.deck_config_health_check())),
    })
}

/// The preset selector's and its menu's wording (apart from
/// `deck_option_labels`: one json! that size passes the recursion limit).
fn preset_labels(tr: &I18n) -> Value {
    let s = |text: std::borrow::Cow<str>| without_bidi_isolates(&text);
    json!({
        "today_only": s(tr.deck_config_today_only()),
        "new_cards_ignore_review_limit": s(tr.deck_config_new_cards_ignore_review_limit()),
        "apply_all_parent_limits": s(tr.deck_config_apply_all_parent_limits()),
        "same_day_reviews_ignore_limit": s(tr.deck_config_same_day_reviews_ignore_review_limit()),
        "add_preset": s(tr.deck_config_add_group()),
        "clone_preset": s(tr.deck_config_clone_group()),
        "rename_preset": s(tr.deck_config_rename_group()),
        "remove_preset": s(tr.deck_config_remove_group()),
        "save_to_all_subdecks": s(tr.deck_config_save_to_all_subdecks()),
        "preset_name_prompt": s(tr.deck_config_name_prompt()),
        "will_require_full_sync": s(tr.deck_config_will_require_full_sync()),
        "default_preset_cant_be_removed": s(tr.scheduling_the_default_configuration_cant_be_removed()),
    })
}

fn deck_option_values(c: &DeckConfigInner) -> Value {
    let mut values = basic_option_values(c);
    for more in [
        scheduler_option_values(c),
        fsrs_advanced_values(c),
        crate::display_order::values(c),
        json!({ "easy_days": crate::easy_days::easy_days(c) }),
    ] {
        merge(&mut values, more);
    }
    values
}

/// `more`'s keys into the object `into`.
fn merge(into: &mut Value, more: Value) {
    if let (Some(all), Value::Object(more)) = (into.as_object_mut(), more) {
        all.extend(more);
    }
}

fn basic_option_values(c: &DeckConfigInner) -> Value {
    use anki_proto::deck_config::deck_config::config::LeechAction;
    json!({
        "new_per_day": c.new_per_day,
        "reviews_per_day": c.reviews_per_day,
        "same_day_reviews_ignore_limit": c.same_day_reviews_ignore_review_limit,
        // (the fork's: suspended cards fill new-card slots)
        "include_suspended": c.include_suspended_cards_in_learnable_pool,
        "learn_steps": steps_text(&c.learn_steps),
        "graduating_interval_good": c.graduating_interval_good,
        "graduating_interval_easy": c.graduating_interval_easy,
        "relearn_steps": steps_text(&c.relearn_steps),
        "minimum_lapse_interval": c.minimum_lapse_interval,
        "leech_threshold": c.leech_threshold,
        "leech_action": if c.leech_action == LeechAction::TagOnly as i32 { "tag" } else { "suspend" },
        "bury_new": c.bury_new,
        "bury_reviews": c.bury_reviews,
        "bury_interday_learning": c.bury_interday_learning,
        "maximum_review_interval": c.maximum_review_interval,
        "desired_retention": c.desired_retention,
        "starting_ease": c.initial_ease,
        "easy_bonus": c.easy_multiplier,
        "interval_modifier": c.interval_multiplier,
        "hard_interval": c.hard_multiplier,
        "new_interval": c.lapse_multiplier,
        "disable_autoplay": c.disable_autoplay,
        "skip_question_when_replaying_answer": c.skip_question_when_replaying_answer,
        "show_timer": c.show_timer,
        "stop_timer_on_answer": c.stop_timer_on_answer,
        "cap_answer_time_to_secs": c.cap_answer_time_to_secs,
        "seconds_to_show_question": c.seconds_to_show_question,
        "seconds_to_show_answer": c.seconds_to_show_answer,
        "wait_for_audio": c.wait_for_audio,
        "question_action": question_action_name(c.question_action),
        "answer_action": answer_action_name(c.answer_action),
        "fsrs_version": fsrs_version_name(c.fsrs_version),
        "fsrs_minimum_interval": minimum_interval_text(c.fsrs_minimum_interval_secs),
        // FSRS-7 optimizing (kept in the preset's extra JSON, as the fork does)
        "fsrs_include_same_day": crate::optimize::include_same_day(c),
        "fsrs_scheduling_penalties": crate::optimize::scheduling_penalties(c),
    })
}

/// The scheduler choice and RWKV options (`deck_option_values` too; apart:
/// one json! that size passes the macro recursion limit).
fn scheduler_option_values(c: &DeckConfigInner) -> Value {
    json!({
        // The desktop's scheduler choice (src/scheduler_choice.rs).
        "scheduler": crate::scheduler_choice::scheduler(c),
        "due_dates": crate::scheduler_choice::due_date_scheduler(c),
        // RWKV options, as the desktop's RWKV section has them.
        "rwkv_minimum_reviews_per_day": c.rwkv_review_minimum_reviews_per_day,
        "rwkv_new_cards_ignore_minimum": c.rwkv_review_new_cards_ignore_minimum_reviews,
        "rwkv_min_intervening_reviews": c.rwkv_review_min_intervening_reviews,
        "rwkv_min_elapsed_secs": c.rwkv_review_min_elapsed_secs,
        "rwkv_enforce_grade_order": c.rwkv_review_enforce_grade_order,
        "rwkv_precompute_next_card": c.rwkv_review_precompute_next_card,
        "rwkv_candidate_refresh": c.rwkv_review_candidate_refresh_enabled,
        "rwkv_refresh_interval": c.rwkv_review_refresh_interval,
    })
}

/// The fork's FSRS Advanced settings that are the preset's.
fn fsrs_advanced_values(c: &DeckConfigInner) -> Value {
    json!({
        // Dynamic desired retention (FSRS-7): on only with a calibration,
        // which optimizing with it on makes.
        "fsrs_dynamic_retention": c.fsrs_dynamic_desired_retention_enabled,
        "fsrs_dynamic_retention_calibrated": crate::optimize::dynamic_retention_calibrated(c),
        "fsrs_dynamic_retention_clamp": c.fsrs_dynamic_desired_retention_clamp,
        "param_search": c.param_search,
        "evaluation_search": crate::optimize::evaluation_search(c),
    })
}

/// The FSRS-7 fork's FSRS version of a preset: "7" (the default), "6", "5", "4".
fn fsrs_version_name(version: i32) -> &'static str {
    use anki_proto::deck_config::deck_config::config::FsrsVersion;
    match FsrsVersion::try_from(version).unwrap_or(FsrsVersion::Seven) {
        FsrsVersion::Seven => "7",
        FsrsVersion::Six => "6",
        FsrsVersion::Five => "5",
        FsrsVersion::Four => "4",
    }
}

fn parse_fsrs_version(name: &str) -> Option<anki_proto::deck_config::deck_config::config::FsrsVersion> {
    use anki_proto::deck_config::deck_config::config::FsrsVersion;
    Some(match name {
        "7" => FsrsVersion::Seven,
        "6" => FsrsVersion::Six,
        "5" => FsrsVersion::Five,
        "4" => FsrsVersion::Four,
        _ => return None,
    })
}

const MINIMUM_INTERVAL_UNITS: [(&str, u32); 4] = [("d", 86_400), ("h", 3_600), ("m", 60), ("s", 1)];

/// The minimum interval of FSRS same-day (re)learning, as the fork writes it:
/// the largest unit that divides it (90 -> "90s", 600 -> "10m"). 0 is the
/// fork's "unset", which means 1 second.
fn minimum_interval_text(secs: u32) -> String {
    let secs = secs.max(1);
    let (suffix, unit) = MINIMUM_INTERVAL_UNITS.iter().find(|(_, unit)| secs % unit == 0).unwrap();
    format!("{}{suffix}", secs / unit)
}

/// "10m" -> 600: a whole number and one unit (d, h, m, s), at most 100 years.
fn parse_minimum_interval(text: &str) -> Option<u32> {
    let text = text.trim().to_ascii_lowercase();
    let split = text.find(|c: char| !c.is_ascii_digit())?;
    let amount: u64 = text[..split].parse().ok().filter(|&n| n > 0)?;
    let (_, unit) = MINIMUM_INTERVAL_UNITS.iter().find(|(suffix, _)| *suffix == &text[split..])?;
    Some((amount * *unit as u64).min(36_500 * 86_400) as u32)
}

fn set_deck_option(c: &mut DeckConfigInner, key: &str, value: &Value) -> std::result::Result<(), ApiError> {
    use anki_proto::deck_config::deck_config::config::LeechAction;
    let bad = || ApiError::new("args", format!("invalid value for {key}: {value}"));
    let count = || value.as_u64().filter(|&n| n <= 9999).map(|n| n as u32).ok_or_else(bad);
    let days = || value.as_u64().filter(|&n| (1..=36500).contains(&n)).map(|n| n as u32).ok_or_else(bad);
    let ratio = || value.as_f64().filter(|n| n.is_finite() && *n >= 0.0).map(|n| n as f32).ok_or_else(bad);
    let flag = || value.as_bool().ok_or_else(bad);
    let steps = || value.as_str().and_then(parse_steps).ok_or_else(bad);
    if let Some(set) = crate::display_order::set(c, key, value) {
        return set.map_err(|e| ApiError::new("args", e));
    }
    match key {
        "easy_days" => crate::easy_days::set_easy_days(c, value).map_err(|e| ApiError::new("args", e))?,
        "new_per_day" => c.new_per_day = count()?,
        "reviews_per_day" => c.reviews_per_day = count()?,
        "same_day_reviews_ignore_limit" => c.same_day_reviews_ignore_review_limit = flag()?,
        "learn_steps" => c.learn_steps = steps()?,
        "graduating_interval_good" => c.graduating_interval_good = days()?,
        "graduating_interval_easy" => c.graduating_interval_easy = days()?,
        "relearn_steps" => c.relearn_steps = steps()?,
        "minimum_lapse_interval" => c.minimum_lapse_interval = days()?,
        "leech_threshold" => c.leech_threshold = count()?,
        "leech_action" => {
            c.leech_action = match value.as_str() {
                Some("suspend") => LeechAction::Suspend as i32,
                Some("tag") => LeechAction::TagOnly as i32,
                _ => return Err(bad()),
            }
        }
        "bury_new" => c.bury_new = flag()?,
        "bury_reviews" => c.bury_reviews = flag()?,
        "bury_interday_learning" => c.bury_interday_learning = flag()?,
        "maximum_review_interval" => c.maximum_review_interval = days()?,
        "desired_retention" => {
            c.desired_retention = Some(ratio()?).filter(|r| (0.7..=0.99).contains(r)).ok_or_else(bad)?
        }
        "starting_ease" => c.initial_ease = Some(ratio()?).filter(|r| (1.31..=5.0).contains(r)).ok_or_else(bad)?,
        "easy_bonus" => c.easy_multiplier = Some(ratio()?).filter(|r| (1.0..=5.0).contains(r)).ok_or_else(bad)?,
        "interval_modifier" => {
            c.interval_multiplier = Some(ratio()?).filter(|r| (0.5..=2.0).contains(r)).ok_or_else(bad)?
        }
        "hard_interval" => c.hard_multiplier = Some(ratio()?).filter(|r| (0.5..=1.3).contains(r)).ok_or_else(bad)?,
        "new_interval" => c.lapse_multiplier = Some(ratio()?).filter(|r| *r <= 1.0).ok_or_else(bad)?,
        "disable_autoplay" => c.disable_autoplay = flag()?,
        "skip_question_when_replaying_answer" => c.skip_question_when_replaying_answer = flag()?,
        "show_timer" => c.show_timer = flag()?,
        "stop_timer_on_answer" => c.stop_timer_on_answer = flag()?,
        "cap_answer_time_to_secs" => {
            c.cap_answer_time_to_secs = value.as_u64().filter(|n| (1..=7200).contains(n)).ok_or_else(bad)? as u32
        }
        "seconds_to_show_question" => {
            c.seconds_to_show_question = Some(ratio()?).filter(|s| *s <= 9999.0).ok_or_else(bad)?
        }
        "seconds_to_show_answer" => c.seconds_to_show_answer = Some(ratio()?).filter(|s| *s <= 9999.0).ok_or_else(bad)?,
        "wait_for_audio" => c.wait_for_audio = flag()?,
        "question_action" => {
            use anki_proto::deck_config::deck_config::config::QuestionAction;
            c.question_action = match value.as_str() {
                Some("show_answer") => QuestionAction::ShowAnswer as i32,
                Some("reminder") => QuestionAction::ShowReminder as i32,
                _ => return Err(bad()),
            }
        }
        "answer_action" => {
            use anki_proto::deck_config::deck_config::config::AnswerAction;
            c.answer_action = match value.as_str() {
                Some("bury") => AnswerAction::BuryCard as i32,
                Some("again") => AnswerAction::AnswerAgain as i32,
                Some("good") => AnswerAction::AnswerGood as i32,
                Some("hard") => AnswerAction::AnswerHard as i32,
                Some("reminder") => AnswerAction::ShowReminder as i32,
                _ => return Err(bad()),
            }
        }
        "fsrs_version" => {
            c.fsrs_version = value.as_str().and_then(parse_fsrs_version).ok_or_else(bad)? as i32;
        }
        "fsrs_minimum_interval" => {
            c.fsrs_minimum_interval_secs = value.as_str().and_then(parse_minimum_interval).ok_or_else(bad)?;
        }
        "fsrs_include_same_day" => crate::optimize::set_include_same_day(c, flag()?),
        "fsrs_dynamic_retention" => {
            let on = flag()?;
            // (Anki can't schedule the preset's cards with it on and no
            // calibration: `optimize {calibrate_dynamic_retention}` makes one)
            if on && !crate::optimize::dynamic_retention_calibrated(c) {
                return Err(ApiError::new("needs_calibration", "dynamic desired retention needs a calibration"));
            }
            c.fsrs_dynamic_desired_retention_enabled = on;
        }
        "fsrs_dynamic_retention_clamp" => c.fsrs_dynamic_desired_retention_clamp = flag()?,
        "param_search" => c.param_search = value.as_str().ok_or_else(bad)?.trim().to_string(),
        "evaluation_search" => crate::optimize::set_evaluation_search(c, value.as_str().ok_or_else(bad)?),
        "fsrs_scheduling_penalties" => crate::optimize::set_scheduling_penalties(c, flag()?),
        "scheduler" => {
            if !value.as_str().is_some_and(|choice| crate::scheduler_choice::set_scheduler(c, choice)) {
                return Err(bad());
            }
        }
        "due_dates" => {
            if !value.as_str().is_some_and(|choice| crate::scheduler_choice::set_due_date_scheduler(c, choice)) {
                return Err(bad());
            }
        }
        // (the desktop's limits for each, ts/routes/deck-options/RwkvOptions.svelte)
        "rwkv_minimum_reviews_per_day" => {
            c.rwkv_review_minimum_reviews_per_day = value.as_u64().filter(|n| *n <= 9999).ok_or_else(bad)? as u32
        }
        "rwkv_min_intervening_reviews" => {
            c.rwkv_review_min_intervening_reviews = value.as_u64().filter(|n| *n <= 10_000).ok_or_else(bad)? as u32
        }
        "rwkv_min_elapsed_secs" => {
            c.rwkv_review_min_elapsed_secs = value.as_u64().filter(|n| *n <= 86_400).ok_or_else(bad)? as u32
        }
        "rwkv_enforce_grade_order" => c.rwkv_review_enforce_grade_order = flag()?,
        "rwkv_new_cards_ignore_minimum" => c.rwkv_review_new_cards_ignore_minimum_reviews = flag()?,
        "include_suspended" => c.include_suspended_cards_in_learnable_pool = flag()?,
        "rwkv_precompute_next_card" => c.rwkv_review_precompute_next_card = flag()?,
        "rwkv_candidate_refresh" => c.rwkv_review_candidate_refresh_enabled = flag()?,
        "rwkv_refresh_interval" => {
            c.rwkv_review_refresh_interval =
                value.as_u64().filter(|n| (1..=10_000).contains(n)).ok_or_else(bad)? as u32
        }
        _ => return Err(ApiError::new("args", format!("unknown deck option {key}"))),
    }
    Ok(())
}

/// Learning steps (minutes) as Anki writes them: "1m 10m 1d".
fn steps_text(steps: &[f32]) -> String {
    steps
        .iter()
        .map(|&minutes| {
            if minutes >= 1440.0 && (minutes % 1440.0).abs() < 0.001 {
                format!("{}d", minutes / 1440.0)
            } else if minutes >= 60.0 && (minutes % 60.0).abs() < 0.001 {
                format!("{}h", minutes / 60.0)
            } else if minutes < 1.0 {
                format!("{}s", (minutes * 60.0).round())
            } else {
                format!("{minutes}m")
            }
        })
        .collect::<Vec<_>>()
        .join(" ")
}

/// "1m 10m 1d" (s, m, h, d; minutes without a unit) to minutes; None if any
/// step is not a positive duration.
fn parse_steps(text: &str) -> Option<Vec<f32>> {
    text.split_whitespace()
        .map(|step| {
            let split = step.find(|c: char| c.is_ascii_alphabetic()).unwrap_or(step.len());
            let number: f32 = step[..split].parse().ok().filter(|n: &f32| n.is_finite() && *n > 0.0)?;
            let minutes = match &step[split..] {
                "" | "m" => 1.0,
                "s" => 1.0 / 60.0,
                "h" => 60.0,
                "d" => 1440.0,
                _ => return None,
            };
            Some(number * minutes)
        })
        .collect()
}

/// An Anki search for a deck and its subdecks, the name escaped.
fn deck_search(name: &str) -> String {
    let escaped: String = name
        .chars()
        .flat_map(|c| match c {
            '\\' | '"' | '*' | '_' => vec!['\\', c],
            _ => vec![c],
        })
        .collect();
    format!("deck:\"{escaped}\"")
}

fn find_deck_node(node: &DeckTreeNode, deck_id: i64) -> Option<&DeckTreeNode> {
    if node.deck_id == deck_id {
        return Some(node);
    }
    node.children.iter().find_map(|child| find_deck_node(child, deck_id))
}

fn flatten_tree(node: &DeckTreeNode, out: &mut Vec<Value>) {
    for child in &node.children {
        out.push(json!({
            "id": child.deck_id,
            "name": child.name,
            "level": child.level,
            "collapsed": child.collapsed,
            "has_children": !child.children.is_empty(),
            "filtered": child.filtered,
            "new": child.new_count,
            "learn": child.learn_count,
            "review": child.review_count,
        }));
        if !child.collapsed {
            flatten_tree(child, out);
        }
    }
}

/// `{{hint:Field}}` renders a link whose onclick script reveals a hidden div
/// (rslib template_filters.rs, hint_filter). The card view runs no JavaScript,
/// so point the link at `anki-hint:<div id>` and let the frontend reveal it.
fn native_hints(html: &str) -> String {
    const LINK: &str = "<a class=hint href=\"#\"";
    const GET: &str = "document.getElementById('";
    let mut out = String::with_capacity(html.len());
    let mut rest = html;
    while let Some(start) = rest.find(LINK) {
        let after = &rest[start + LINK.len()..];
        // The div id is in the onclick handler that follows the href.
        let id = after
            .find(GET)
            .map(|i| &after[i + GET.len()..])
            .and_then(|s| s.find('\'').map(|end| &s[..end]))
            .filter(|id| id.chars().all(|c| c.is_ascii_alphanumeric()));
        out.push_str(&rest[..start]);
        match id {
            Some(id) => out.push_str(&format!("<a class=hint href=\"anki-hint:{id}\"")),
            None => out.push_str(LINK),
        }
        rest = after;
    }
    out.push_str(rest);
    out
}

/// Replace `[anki:play:q:0]` markers with links the card view can activate.
fn play_links(html: &str, side: &str) -> String {
    let marker = format!("[anki:play:{side}:");
    let mut out = String::with_capacity(html.len());
    let mut rest = html;
    while let Some(start) = rest.find(&marker) {
        let after = &rest[start + marker.len()..];
        let Some(end) = after.find(']') else { break };
        let index = &after[..end];
        if index.chars().all(|c| c.is_ascii_digit()) {
            out.push_str(&rest[..start]);
            // (the drawing is Anki's: templates have styles for its parts)
            out.push_str(&format!(
                concat!(
                    r#"<a class="replay-button soundLink" href="playsound:{side}:{index}">"#,
                    r#"<svg class="playImage" viewBox="0 0 64 64" version="1.1"><circle cx="32" cy="32" r="29"/>"#,
                    r#"<path d="M56.502,32.301l-37.502,20.101l0.329,-40.804l37.173,20.703Z"/></svg></a>"#
                ),
                side = side,
                index = index
            ));
        } else {
            out.push_str(&rest[..start + marker.len() + end + 1]);
        }
        rest = &after[end + 1..];
    }
    out.push_str(rest);
    out
}

/// Collapses or expands a deck in the deck list without making the collection
/// "modified": Anki counts a collapse as a change, and the sync icon then
/// showed changes to send after only that. The deck keeps its pending usn, so
/// its state still goes up with the next sync that has real changes.
fn collapse_quietly(col: &mut Collection, did: DeckId, collapsed: bool) -> anki::error::Result<()> {
    let modified: i64 = col.storage.db().query_row("select mod from col", [], |r| r.get(0))?;
    col.set_deck_collapsed(did, collapsed, DeckCollapseScope::Reviewer)?;
    col.storage.db().execute("update col set mod = ?1", [modified])?;
    Ok(())
}

#[cfg(test)]
mod test {
    use super::*;

    #[test]
    fn collapsing_is_pending_but_not_a_change() {
        use anki_proto::sync::sync_status_response::Required;
        let dir = tempfile::tempdir().unwrap();
        let mut col = anki::collection::CollectionBuilder::new(dir.path().join("collection.anki2")).build().unwrap();
        let parent = col.get_or_create_normal_deck("Parent").unwrap().id;
        col.get_or_create_normal_deck("Parent::Child").unwrap();
        col.storage.db().execute("update col set ls = max(mod, scm)", []).unwrap();
        col.storage.db().execute("update decks set usn = 0", []).unwrap();
        assert_eq!(col.sync_status_offline().unwrap(), Required::NoChanges);

        // New decks start collapsed: expand, then collapse again.
        collapse_quietly(&mut col, parent, false).unwrap();
        assert_eq!(col.sync_status_offline().unwrap(), Required::NoChanges);
        assert!(!col.get_deck(parent).unwrap().unwrap().common.study_collapsed);
        let usn: i32 = col.storage.db().query_row("select usn from decks where id = ?1", [parent.0], |r| r.get(0)).unwrap();
        assert_eq!(usn, -1);

        collapse_quietly(&mut col, parent, true).unwrap();
        assert!(col.get_deck(parent).unwrap().unwrap().common.study_collapsed);
        assert_eq!(col.sync_status_offline().unwrap(), Required::NoChanges);
    }

    #[test]
    fn media_downloads_read_from_debug_form() {
        use anki::sync::media::progress::MediaSyncProgress;
        let progress = MediaSyncProgress {
            checked: 7,
            downloaded_files: 11236,
            downloaded_deletions: 3,
            uploaded_files: 1,
            uploaded_deletions: 0,
        };
        // As Progress::MediaSync's derived Debug writes it inside Some(..).
        assert_eq!(media_downloads(&format!("Some(MediaSync({progress:?}))")), Some((11236, 3)));
        assert_eq!(media_downloads("Some(NormalSync(NormalSyncProgress { .. }))"), None);
        assert_eq!(media_downloads("None"), None);
        // And the collection's shared state starts empty.
        assert_eq!(SharedProgress::new().media_downloads(), None);
        assert_eq!(media_transfers(&format!("Some(MediaSync({progress:?}))")), Some(11240));
        let nothing = MediaSyncProgress { checked: 40, ..Default::default() };
        assert_eq!(media_transfers(&format!("Some(MediaSync({nothing:?}))")), Some(0));
        assert_eq!(media_transfers("None"), None);
    }

    #[test]
    fn fsrs_minimum_interval_as_the_fork_writes_it() {
        assert_eq!(minimum_interval_text(0), "1s");
        assert_eq!(minimum_interval_text(90), "90s");
        assert_eq!(minimum_interval_text(600), "10m");
        assert_eq!(minimum_interval_text(7_200), "2h");
        assert_eq!(minimum_interval_text(86_400), "1d");
        for text in ["1s", "90s", "10m", "2h", "1d"] {
            assert_eq!(minimum_interval_text(parse_minimum_interval(text).unwrap()), text);
        }
        assert_eq!(parse_minimum_interval(" 10M "), Some(600));
        for bad in ["", "0m", "10", "m", "1.5h", "10 m", "-1s", "3w"] {
            assert_eq!(parse_minimum_interval(bad), None, "{bad:?}");
        }
    }

    #[test]
    fn fsrs_versions_and_their_parameters() {
        let mut c = DeckConfigInner::default();
        // FSRS-7 is the fork's default (0).
        assert_eq!(fsrs_version_name(c.fsrs_version), "7");
        c.fsrs_params_6 = vec![0.5; 21];
        assert!(crate::optimize::params(&c).is_empty());
        for name in ["7", "6", "5", "4"] {
            c.fsrs_version = parse_fsrs_version(name).unwrap() as i32;
            assert_eq!(fsrs_version_name(c.fsrs_version), name);
        }
        assert_eq!(parse_fsrs_version("8"), None);
        c.fsrs_version = parse_fsrs_version("6").unwrap() as i32;
        assert_eq!(crate::optimize::params(&c).len(), 21);
        crate::optimize::params_mut(&mut c).clear();
        assert!(c.fsrs_params_6.is_empty());
    }

    #[test]
    fn hint_links_point_at_their_div() {
        // Exactly what rslib's hint filter emits.
        let html = "<a class=hint href=\"#\"\nonclick=\"this.style.display='none';\n\
                    document.getElementById('hint83fe48607f0f3a66').style.display='block';\n\
                    return false;\" draggable=false>\nfield</a>\n\
                    <div id=\"hint83fe48607f0f3a66\" class=hint style=\"display: none\">foo</div>";
        let out = native_hints(html);
        assert!(out.starts_with("<a class=hint href=\"anki-hint:hint83fe48607f0f3a66\""), "{out}");
        assert!(out.ends_with(r#"<div id="hint83fe48607f0f3a66" class=hint style="display: none">foo</div>"#));
        assert_eq!(native_hints("no hints"), "no hints");
    }

    /// The deck list's streak and pace come from one review-log query now,
    /// not rslib's `graphs` (which reads every card and works out every graph:
    /// seconds on the console for a big collection). Same numbers: checked
    /// against the Reviews graph on a log with every kind of entry, reviews
    /// on both sides of the day boundary, gaps, and entries older than the window.
    #[test]
    fn review_days_match_the_reviews_graph() {
        use anki::services::StatsService;
        use anki_proto::stats::graphs_response::review_counts_and_times::Reviews;

        let dir = tempfile::tempdir().unwrap();
        let mut col = CollectionBuilder::new(dir.path().join("collection.anki2")).build().unwrap();
        let next_day_at = col.timing_today().unwrap().next_day_at.0;
        {
            let db = col.storage.db();
            let mut id = 0i64;
            let mut add = |at_ms: i64, kind: i64, time: i64| {
                id += 1;
                // (a distinct id each: a few ms apart at most)
                db.execute(
                    "insert into revlog (id, cid, usn, ease, ivl, lastIvl, factor, time, type) \
                     values (?1, ?2, 0, 3, 1, ?3, 2500, ?4, ?5)",
                    [at_ms + id % 7, 1000 + id % 13, if id % 3 == 0 { 30 } else { 2 }, time, kind],
                )
                .unwrap();
            };
            // a gap now and then breaks the streak, as a day off would
            let gap = |ago: i64| ago % 37 == 5 || ago == 2;
            for ago in 0..=430i64 {
                if gap(ago) {
                    continue;
                }
                let day_start = (next_day_at - (ago + 1) * 86_400) * 1000;
                for n in 0..(1 + ago % 4) {
                    // every kind: learn, review, relearn, filtered, manual, rescheduled
                    add(day_start + 3_600_000 * (n + 1), (ago + n) % 6, 4_000 + 1_000 * (ago % 9));
                }
                // the day's last millisecond, and its very first second, which
                // both count with the day before (as the graph has it): not
                // next to a gap, which it would fill
                add(day_start + 86_400_000 - 8, 0, 9_000);
                if !gap(ago + 1) {
                    add(day_start, 1, 7_000);
                }
            }
        }

        let graphs = col
            .graphs(anki_proto::stats::GraphsRequest { search: String::new(), days: STREAK_DAYS })
            .unwrap()
            .reviews
            .unwrap();
        let total = |r: &Reviews| [r.learn, r.relearn, r.young, r.mature, r.filtered].iter().map(|&n| n as u64).sum::<u64>();
        let mut expected: HashMap<i64, (u64, u64)> = HashMap::new();
        for (day, r) in &graphs.count {
            let ms = graphs.time.get(day).map_or(0, total);
            if total(r) > 0 {
                expected.insert(-(*day as i64), (total(r), ms));
            }
        }
        let got = review_days(&col, next_day_at, STREAK_DAYS).unwrap();
        let got: HashMap<i64, (u64, u64)> = got.into_iter().filter(|(_, (n, _))| *n > 0).collect();
        assert!(expected.len() > 300, "the graph saw only {} days", expected.len());
        let mut days: Vec<_> = expected.keys().chain(got.keys()).copied().collect();
        days.sort();
        days.dedup();
        for day in days {
            assert_eq!(got.get(&day), expected.get(&day), "{day} days ago");
        }

        // And what the deck list shows from them.
        let daily = daily_stats_from(7, &got);
        let old = daily_stats_from(7, &expected);
        assert_eq!(daily.streak_before_today, old.streak_before_today);
        assert_eq!(daily.secs_per_card, old.secs_per_card);
        // (yesterday back to the gap two days ago)
        assert_eq!(daily.streak_before_today, 1);
        assert!(daily.secs_per_card > 0.0);
    }
}

fn av_json(tags: &[anki_proto::card_rendering::AvTag]) -> Value {
    tags.iter()
        .map(|tag| match &tag.value {
            Some(av_tag::Value::SoundOrVideo(file)) => json!({ "kind": "sound", "file": file }),
            Some(av_tag::Value::Tts(tts)) => json!({
                "kind": "tts",
                "text": tts.field_text,
                "lang": tts.lang,
            }),
            None => json!({ "kind": "none" }),
        })
        .collect()
}
