//! Update check against the project's GitHub releases, and the download of
//! a newer `.nro` (the app swaps it in when it exits).
//!
//! The download stays out of studying's way: it runs on a thread of its own
//! at the lowest priority (the UI, RWKV and syncing always go first), and
//! holds (no network, no SD card) while the reviewer is open and while the
//! CPU boost is held: heavy work someone waits on, such as loading or
//! rebuilding RWKV, or an FSRS optimization. It picks up where it stopped,
//! after a dropped connection and at the next launch (its `.part` file is
//! kept, named for the version). Its progress is read without the
//! backend's state lock. Only a whole file, of the release's size and digest,
//! becomes the pending update, with its version next to it.

use std::io::Write;
use std::path::Path;
use std::path::PathBuf;
use std::sync::atomic::AtomicBool;
use std::sync::atomic::Ordering;
use std::sync::Arc;
use std::sync::Mutex;
use std::time::Duration;

use reqwest::Client;
use reqwest::StatusCode;
use serde_json::json;
use serde_json::Value;
use sha2::Digest;
use sha2::Sha256;

/// The FSRS-7 edition follows its own releases (pre-releases tagged
/// "vX.Y.Z-fsrs7"), never the regular ones: those would replace it with the
/// regular build. The newest come first.
const RELEASES: &str = "https://api.github.com/repos/lukasheber/AnkiNX/releases?per_page=30";
const EDITION_SUFFIX: &str = "-fsrs7";
const USER_AGENT: &str = concat!("AnkiNX/", env!("CARGO_PKG_VERSION"));
/// The release asset that is the app (the edition's).
const ASSET: &str = "AnkiNX-fsrs7.nro";

/// The newest published edition release that has the app: GitHub lists
/// releases newest first; drafts and other builds' releases are skipped.
fn edition_release(releases: &Value) -> Option<&Value> {
    releases.as_array()?.iter().find(|r| {
        r["draft"] != true
            && r["tag_name"].as_str().is_some_and(|t| t.ends_with(EDITION_SUFFIX))
            && r["assets"].as_array().is_some_and(|a| a.iter().any(|a| a["name"] == ASSET))
    })
}

/// How often a paused download looks whether it may go on.
const PAUSE_POLL: Duration = Duration::from_millis(250);
/// A connection that sends nothing for this long is dropped (and resumed).
const STALL: Duration = Duration::from_secs(30);
/// Attempts in a row without progress before the download gives up (until
/// the next launch).
const ATTEMPTS: u32 = 5;
/// The download thread's stack (TLS and HTTP in a runtime of its own).
const STACK: usize = 2 << 20;
/// Reads and writes of the file in blocks this big: few, large requests to
/// the SD card (each one a request to the system's file service).
const BLOCK: usize = 512 << 10;

/// Progress of a download, shared with the thread writing it.
#[derive(Default)]
pub struct Download {
    pub received: u64,
    pub total: u64,
    pub done: bool,
    pub error: Option<String>,
}

pub type Progress = Arc<Mutex<Download>>;

/// The download, if one was started in this run.
struct Job {
    version: String,
    progress: Progress,
    cancel: Arc<AtomicBool>,
    thread: Option<std::thread::JoinHandle<()>>,
}

static JOB: Mutex<Option<Job>> = Mutex::new(None);
/// While set (the reviewer is open), the download reads nothing.
static PAUSED: AtomicBool = AtomicBool::new(false);

/// Whether the download should hold: studying, or heavy work.
fn held() -> bool {
    PAUSED.load(Ordering::Relaxed) || crate::boost::held()
}

/// "v0.10.1" > "0.9.3": numeric, per component.
pub fn is_newer(latest: &str, current: &str) -> bool {
    let parse = |v: &str| -> Vec<u64> {
        v.trim_start_matches('v')
            .split(['.', '-', '+'])
            .take(3)
            .map(|p| p.parse().unwrap_or(0))
            .collect()
    };
    parse(latest) > parse(current)
}

/// The latest edition release: version, whether it is newer than this build,
/// the `.nro` download, its size and digest, and the release notes.
pub async fn check(client: &Client) -> Result<Value, String> {
    let response = client
        .get(RELEASES)
        .header("User-Agent", USER_AGENT)
        .header("Accept", "application/vnd.github+json")
        .timeout(Duration::from_secs(20))
        .send()
        .await
        .map_err(|e| e.to_string())?;
    if !response.status().is_success() {
        return Err(format!("GitHub: {}", response.status()));
    }
    let body = response.bytes().await.map_err(|e| e.to_string())?;
    let releases: Value = serde_json::from_slice(&body).map_err(|e| e.to_string())?;
    let Some(release) = edition_release(&releases) else {
        return Err("no FSRS-7 edition release found".into());
    };
    let tag = release["tag_name"].as_str().unwrap_or_default();
    let asset = release["assets"]
        .as_array()
        .and_then(|assets| assets.iter().find(|a| a["name"] == ASSET));
    Ok(json!({
        "latest": tag.trim_start_matches('v'),
        "newer": is_newer(tag, env!("CARGO_PKG_VERSION")),
        "url": asset.and_then(|a| a["browser_download_url"].as_str()),
        "size": asset.and_then(|a| a["size"].as_u64()),
        "digest": asset.and_then(|a| a["digest"].as_str()),
        "notes": release["body"].as_str().unwrap_or_default(),
        "page": release["html_url"].as_str().unwrap_or_default(),
    }))
}

/// What to download: the `.nro` of `version` at `url`, to `path` (the pending
/// update), `size` bytes (0: unknown) with `digest` ("sha256:<hex>", if
/// GitHub gave one).
pub struct Request {
    pub url: String,
    pub path: PathBuf,
    pub version: String,
    pub size: u64,
    pub digest: Option<String>,
}

/// Start the download, unless it is already running (for this version:
/// nothing to do).
pub fn start(request: Request) -> Result<(), String> {
    let mut job = JOB.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if let Some(running) = job.as_ref() {
        if !running.progress.lock().unwrap().done {
            return if running.version == request.version {
                Ok(())
            } else {
                Err("an update is already downloading".into())
            };
        }
    }
    if let Some(mut ended) = job.take() {
        if let Some(thread) = ended.thread.take() {
            let _ = thread.join();
        }
    }
    let progress = Progress::default();
    let cancel = Arc::new(AtomicBool::new(false));
    let version = request.version.clone();
    let thread = {
        let (progress, cancel) = (progress.clone(), cancel.clone());
        std::thread::Builder::new()
            .name("update".into())
            .stack_size(STACK)
            .spawn(move || {
                crate::threads::background();
                let result = tokio::runtime::Builder::new_current_thread()
                    .enable_all()
                    .build()
                    .map_err(|e| e.to_string())
                    .and_then(|runtime| runtime.block_on(download(&request, &progress, &cancel)));
                if let Err(error) = &result {
                    tracing::warn!(%error, version = %request.version, "update download stopped");
                } else {
                    tracing::info!(version = %request.version, "update downloaded");
                }
                let mut p = progress.lock().unwrap();
                p.done = true;
                p.error = result.err();
            })
            .map_err(|e| e.to_string())?
    };
    *job = Some(Job {
        version,
        progress,
        cancel,
        thread: Some(thread),
    });
    Ok(())
}

/// The download's progress (`active` while it runs).
pub fn status() -> Value {
    let job = JOB.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let Some(job) = job.as_ref() else {
        return json!({ "active": false });
    };
    let p = job.progress.lock().unwrap();
    json!({
        "active": !p.done,
        "version": job.version,
        "received": p.received,
        "total": p.total,
        "done": p.done,
        "error": p.error,
        "paused": held(),
    })
}

/// Hold the download (studying) or let it go on.
pub fn pause(paused: bool) {
    PAUSED.store(paused, Ordering::Relaxed);
}

/// At exit: end the download and its thread (a thread left running keeps
/// its stack mapped after the app has gone, see threads.rs). What it got so
/// far stays, for the next launch.
pub fn stop() {
    let job = JOB.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
    if let Some(mut job) = job {
        job.cancel.store(true, Ordering::Relaxed);
        if let Some(thread) = job.thread.take() {
            let _ = thread.join();
        }
    }
}

/// Why an attempt ended early.
enum Stop {
    /// The app is exiting.
    Cancelled,
    /// Worth another attempt (the network).
    Retry(String),
    /// Not (the file, a wrong download).
    Fail(String),
}

/// The version's partial download: `AnkiNX.nro.new.0.13.0.part`.
fn part_path(path: &Path, version: &str) -> PathBuf {
    let mut part = path.as_os_str().to_owned();
    part.push(format!(".{version}.part"));
    PathBuf::from(part)
}

/// Where the pending update's version is written.
fn version_path(path: &Path) -> PathBuf {
    let mut file = path.as_os_str().to_owned();
    file.push(".version");
    PathBuf::from(file)
}

/// Other versions' partial downloads (a release that has been replaced).
fn remove_other_parts(path: &Path, keep: &Path) {
    let (Some(dir), Some(name)) = (path.parent(), path.file_name().and_then(|n| n.to_str())) else {
        return;
    };
    let prefix = format!("{name}.");
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let file = entry.path();
        let other = entry.file_name().to_str().is_some_and(|n| n.starts_with(&prefix) && n.ends_with(".part"));
        if other && file != keep {
            let _ = std::fs::remove_file(&file);
        }
    }
}

async fn download(request: &Request, progress: &Progress, cancel: &AtomicBool) -> Result<(), String> {
    let client = Client::builder()
        .http1_only()
        .connect_timeout(Duration::from_secs(20))
        .build()
        .map_err(|e| e.to_string())?;
    let part = part_path(&request.path, &request.version);
    remove_other_parts(&request.path, &part);
    let mut attempts = 0;
    loop {
        let before = progress.lock().unwrap().received;
        match fetch(&client, request, &part, progress, cancel).await {
            Ok(()) => break,
            Err(Stop::Cancelled) => return Err("cancelled".into()),
            Err(Stop::Fail(error)) => return Err(error),
            Err(Stop::Retry(error)) => {
                // (attempts that got somewhere don't count)
                attempts = if progress.lock().unwrap().received > before { 1 } else { attempts + 1 };
                if attempts >= ATTEMPTS {
                    return Err(error);
                }
                tracing::info!(%error, attempts, "update download resumes");
                if wait(Duration::from_secs(2 * attempts as u64), cancel).await {
                    return Err("cancelled".into());
                }
            }
        }
    }
    // (the check reads the whole file back from the SD card)
    if hold_back(cancel).await {
        return Err("cancelled".into());
    }
    finish(request, &part)
}

/// The whole file checked, then made the pending update.
fn finish(request: &Request, part: &Path) -> Result<(), String> {
    let io = |e: std::io::Error| format!("{}: {e}", part.display());
    let wrong = |error: String| {
        let _ = std::fs::remove_file(part);
        Err(error)
    };
    let length = std::fs::metadata(part).map_err(io)?.len();
    if request.size > 0 && length != request.size {
        return wrong(format!("the download has {length} bytes, not {}", request.size));
    }
    if let Some(expected) = request.digest.as_deref().and_then(|d| d.strip_prefix("sha256:")) {
        let mut hasher = Sha256::new();
        let mut file = std::fs::File::open(part).map_err(io)?;
        let mut block = vec![0; BLOCK];
        loop {
            let read = std::io::Read::read(&mut file, &mut block).map_err(io)?;
            if read == 0 {
                break;
            }
            hasher.update(&block[..read]);
        }
        let actual: String = hasher.finalize().iter().map(|b| format!("{b:02x}")).collect();
        if !actual.eq_ignore_ascii_case(expected) {
            return wrong("the download does not match the release (SHA-256)".into());
        }
    }
    let _ = std::fs::remove_file(&request.path); // Horizon's rename won't replace
    std::fs::rename(part, &request.path).map_err(io)?;
    std::fs::write(version_path(&request.path), &request.version).map_err(io)
}

/// Wait while the download should hold; true if the app exits meanwhile.
async fn hold_back(cancel: &AtomicBool) -> bool {
    if !held() {
        return cancel.load(Ordering::Relaxed);
    }
    let started = std::time::Instant::now();
    tracing::info!(studying = PAUSED.load(Ordering::Relaxed), boost = crate::boost::held(), "update download holds");
    while held() {
        if wait(PAUSE_POLL, cancel).await {
            return true;
        }
    }
    tracing::info!(ms = started.elapsed().as_millis() as u64, "update download goes on");
    cancel.load(Ordering::Relaxed)
}

/// Sleep, unless the app exits first (then true).
async fn wait(duration: Duration, cancel: &AtomicBool) -> bool {
    let mut left = duration;
    while !left.is_zero() {
        if cancel.load(Ordering::Relaxed) {
            return true;
        }
        let step = left.min(PAUSE_POLL);
        tokio::time::sleep(step).await;
        left -= step;
    }
    cancel.load(Ordering::Relaxed)
}

/// One attempt: from what the `.part` file already has to the end.
async fn fetch(
    client: &Client,
    request: &Request,
    part: &Path,
    progress: &Progress,
    cancel: &AtomicBool,
) -> Result<(), Stop> {
    let io = |e: std::io::Error| Stop::Fail(format!("{}: {e}", part.display()));
    let mut have = std::fs::metadata(part).map(|m| m.len()).unwrap_or(0);
    if request.size > 0 && have > request.size {
        std::fs::remove_file(part).map_err(io)?;
        have = 0;
    }
    if request.size > 0 && have == request.size {
        progress.lock().unwrap().received = have;
        return Ok(());
    }
    if hold_back(cancel).await {
        return Err(Stop::Cancelled);
    }
    let mut get = client.get(&request.url).header("User-Agent", USER_AGENT);
    if have > 0 {
        get = get.header("Range", format!("bytes={have}-"));
    }
    let response = tokio::select! {
        response = get.send() => response.map_err(|e| Stop::Retry(e.to_string()))?,
        _ = cancelled(cancel) => return Err(Stop::Cancelled),
    };
    let start = match response.status() {
        StatusCode::PARTIAL_CONTENT => have,
        StatusCode::OK => 0,
        StatusCode::RANGE_NOT_SATISFIABLE => {
            // (the part is not what the server has: start again)
            std::fs::remove_file(part).map_err(io)?;
            return Err(Stop::Retry("range not satisfiable".into()));
        }
        status => return Err(Stop::Retry(format!("{status}"))),
    };
    let mut response = response;
    {
        let mut p = progress.lock().unwrap();
        p.received = start;
        p.total = if request.size > 0 {
            request.size
        } else {
            start + response.content_length().unwrap_or(0)
        };
    }
    let file = if start == 0 {
        std::fs::File::create(part)
    } else {
        std::fs::OpenOptions::new().append(true).open(part)
    }
    .map_err(io)?;
    // (written out when full, and when the attempt ends: what is in the file
    // is where the next attempt resumes)
    let mut file = std::io::BufWriter::with_capacity(BLOCK, file);
    // An NRO has "NRO0" at offset 0x10: refuse anything else (an error page,
    // a wrong asset) before writing much.
    let mut head = Vec::new();
    loop {
        if hold_back(cancel).await {
            return Err(Stop::Cancelled);
        }
        let chunk = tokio::select! {
            chunk = tokio::time::timeout(STALL, response.chunk()) => match chunk {
                Ok(Ok(Some(chunk))) => chunk,
                Ok(Ok(None)) => break,
                Ok(Err(e)) => return Err(Stop::Retry(e.to_string())),
                Err(_) => return Err(Stop::Retry("the connection stalled".into())),
            },
            _ = cancelled(cancel) => return Err(Stop::Cancelled),
        };
        if start == 0 && head.len() < 0x14 {
            head.extend_from_slice(&chunk[..chunk.len().min(0x14 - head.len())]);
            if head.len() == 0x14 && &head[0x10..0x14] != b"NRO0" {
                drop(file);
                let _ = std::fs::remove_file(part);
                return Err(Stop::Fail("the download is not an NRO".into()));
            }
        }
        file.write_all(&chunk).map_err(io)?;
        progress.lock().unwrap().received += chunk.len() as u64;
    }
    file.flush().map_err(io)?;
    file.get_ref().sync_all().map_err(io)?;
    Ok(())
}

/// Resolves when the app exits.
async fn cancelled(cancel: &AtomicBool) {
    while !cancel.load(Ordering::Relaxed) {
        tokio::time::sleep(PAUSE_POLL).await;
    }
}

#[cfg(test)]
mod test {
    use super::edition_release;
    use super::is_newer;
    use super::part_path;
    use super::remove_other_parts;
    use serde_json::json;

    #[test]
    fn follows_edition_releases_only() {
        let asset = |name: &str| json!([{ "name": name }]);
        let releases = json!([
            { "tag_name": "v0.13.0", "draft": false, "assets": asset("AnkiNX.nro") },
            { "tag_name": "v0.12.1-fsrs7", "draft": true, "assets": asset("AnkiNX-fsrs7.nro") },
            { "tag_name": "v0.12.0-fsrs7", "draft": false, "assets": asset("AnkiNX-fsrs7.nro") },
            { "tag_name": "v0.11.1-fsrs7", "draft": false, "assets": asset("AnkiNX-fsrs7.nro") },
        ]);
        assert_eq!(edition_release(&releases).unwrap()["tag_name"], "v0.12.0-fsrs7");
        assert!(edition_release(&json!([{ "tag_name": "v0.12.0", "assets": asset("AnkiNX.nro") }])).is_none());
        assert!(!is_newer("v0.12.0-fsrs7", "0.12.0-fsrs7"));
        assert!(is_newer("v0.12.1-fsrs7", "0.12.0-fsrs7"));
    }

    #[test]
    fn versions() {
        assert!(is_newer("v0.4.0", "0.3.0"));
        assert!(is_newer("v0.10.0", "0.9.9"));
        assert!(is_newer("0.3.1", "0.3.0"));
        assert!(!is_newer("v0.3.0", "0.3.0"));
        assert!(!is_newer("v0.2.9", "0.3.0"));
    }

    #[test]
    fn only_this_versions_part_is_kept() {
        let dir = std::env::temp_dir().join(format!("ankinx-update-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("AnkiNX.nro.new");
        let keep = part_path(&path, "0.13.0");
        assert_eq!(keep.file_name().unwrap(), "AnkiNX.nro.new.0.13.0.part");
        for name in ["AnkiNX.nro.new.0.12.9.part", "AnkiNX.nro.new.part", "AnkiNX.nro", "other.part"] {
            std::fs::write(dir.join(name), b"x").unwrap();
        }
        std::fs::write(&keep, b"x").unwrap();
        remove_other_parts(&path, &keep);
        let mut left: Vec<_> = std::fs::read_dir(&dir)
            .unwrap()
            .map(|e| e.unwrap().file_name().into_string().unwrap())
            .collect();
        left.sort();
        assert_eq!(left, ["AnkiNX.nro", "AnkiNX.nro.new.0.13.0.part", "other.part"]);
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
