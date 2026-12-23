//! C ABI over Anki's Rust backend for the Nintendo Switch frontend: a JSON
//! command API (`ankinx_call`, see `api.rs`) and the backend's build hash.
//! See `include/anki_switch_core.h`.

mod api;
mod boost;
pub mod forest;
mod deck_help;
mod display_order;
mod easy_days;
mod files;
mod math;
mod mhchem;
mod occlusion;
mod optimize;
mod rwkv;
mod sysinfo;
mod threads;
pub mod presets;
mod scheduler_choice;
mod scheduling;
mod update;
pub mod weather;

use std::ffi::c_char;
use std::ffi::CStr;
use std::ffi::CString;

/// Make SQLite's lock-free "unix-none" VFS the default. Horizon's libnx does not
/// provide POSIX advisory locks on files, and the collection is only ever opened
/// by this one process (Anki also uses `locking_mode=exclusive`). This VFS also
/// doesn't track inodes, which Horizon's stat() can't always provide (the
/// open-file fallback in shim/horizon_fixes.h reports inode 0; the default VFS
/// would then report the database as moved: SQLITE_READONLY_DBMOVED).
/// The VFS (shim/sqlite_vfs.c) wraps "unix-none" so that collections saved in
/// WAL mode (AnkiWeb downloads, copies from Anki desktop) can be opened.
fn use_lockless_sqlite_vfs() {
    extern "C" {
        fn ankinx_register_sqlite_vfs() -> i32;
        #[cfg(target_os = "horizon")]
        fn ankinx_install_media_shards();
    }
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| unsafe {
        // Media spread over folders (shim/nx_media_shards.c). Normally in
        // place since before main(); this covers a start where it wasn't.
        #[cfg(target_os = "horizon")]
        ankinx_install_media_shards();
        // On failure SQLite keeps its default VFS; opening then reports the
        // problem as an error instead of the app aborting here.
        let rc = ankinx_register_sqlite_vfs();
        if rc != 0 {
            eprintln!("registering the SQLite VFS failed: {rc}");
        }
    });
}

/// Run a JSON API command (see src/api.rs). `args` may be null or a JSON
/// object. Returns a NUL-terminated JSON string, `{"ok": ...}` or
/// `{"error": "...", "kind": "..."}`; release it with `ankinx_free`.
#[no_mangle]
pub unsafe extern "C" fn ankinx_call(cmd: *const c_char, args: *const c_char) -> *mut c_char {
    let text = |p: *const c_char| {
        if p.is_null() {
            String::new()
        } else {
            CStr::from_ptr(p).to_string_lossy().into_owned()
        }
    };
    // On every platform, so host tests and the desktop preview use the same
    // SQLite I/O path as the Switch.
    use_lockless_sqlite_vfs();
    let response = match api::call(&text(cmd), &text(args)) {
        Ok(value) => serde_json::json!({ "ok": value }),
        Err(err) => err.to_json(),
    };
    // serde_json escapes control characters, so the output never contains NUL.
    CString::new(response.to_string())
        .unwrap_or_default()
        .into_raw()
}


/// Free a string returned by `ankinx_call`. Null is ignored.
#[no_mangle]
pub unsafe extern "C" fn ankinx_free(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

/// NUL-terminated build hash of the bundled Anki backend.
#[no_mangle]
pub extern "C" fn anki_buildhash() -> *const c_char {
    static HASH: std::sync::OnceLock<std::ffi::CString> = std::sync::OnceLock::new();
    HASH.get_or_init(|| std::ffi::CString::new(anki::version::buildhash()).unwrap_or_default())
        .as_ptr()
}
