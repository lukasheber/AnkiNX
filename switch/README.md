# Anki for Nintendo Switch: native port

Anki's Rust backend (`rslib`; on this branch the FSRS-7 fork of Anki
26.11b1, build 124, with our RWKV patch; see `tools/env.sh`) cross-compiled
for Horizon OS as a C static library, `dist/libanki_switch_core.a`, with
`dist/anki_switch_core.h`, plus the `anki_switch_core` crate the app talks to
(a JSON API over Anki's `Collection`). It runs every AnkiNX release on
hardware.

## Build

Inside WSL Ubuntu (Phase 1 environment, `tools/provision_phase1.sh`):

```sh
bash /mnt/c/ankiswitch/tools/fetch_ftl.sh          # once: Anki translation submodules
bash /mnt/c/ankiswitch/switch/build_core.sh        # -> switch/dist/
bash /mnt/c/ankiswitch/switch/tools/check_core.sh  # verify: 0 MISSING symbols
bash /mnt/c/ankiswitch/switch/probes/link_test/build.sh   # link a test .nro
```

Sources live on `C:\ankiswitch`; `tools/sync.sh` mirrors them to `~/ankiswitch`
(same layout), where cargo runs, because building on `/mnt/c` is very slow.

Link the frontend with: `-lanki_switch_core -lnx -lm` (see
`dist/native-static-libs.txt`), using `-specs=switch.specs`.

### Build times, and updating Anki

On this machine WSL has 3.8 GB of RAM, so cargo runs with `-j 2`. Compiling
Anki's `rslib` (the `anki` crate) in release mode then takes about 40 minutes,
and nearly every build time problem comes down to compiling it more than
needed. A build that changes only our code is incremental: a few minutes.

There are two separate build trees, and each compiles `rslib` once from
scratch after an Anki update:

- `~/ankiswitch/target`: the Switch (`build_core.sh`);
- `~/ankiswitch/target-host`: the PC (`test_core_host.sh`, `build_core_host.sh`,
  the `examples/` probes).

Each one compiles `rslib` from scratch again when:

| Cause | How to avoid it |
| --- | --- |
| `tools/env.sh` points at a new Anki commit | Expected: once per tree. |
| The lockfile changes between builds (the 0.13.0-fsrs7 update lost 40 minutes when the PC build and the Switch build resolved tokio differently) | Every script runs `tools/pin_vendored.sh`, so both trees use the same `Cargo.lock`. Keep it that way. |
| The libc fork (`switch/patches/libc.patch`) changes | `build_core.sh` then rebuilds the Switch's std and everything above it on purpose (see the comment there). Fix every libc gap in one go before building. |
| A compile error late in a release build | Run `build_core.sh --check` first (below). |
| Every build, until 0.13.0-fsrs7: Anki's `anki_io` registered the files `anki_proto` generates as inputs, and prost rewrites them on each run, so cargo always saw them as changed | Fixed in `patches/anki.patch` (files in the build script's `OUT_DIR` are no longer inputs). If `anki`/`anki_proto` recompile with nothing changed, run the build with `CARGO_TERM_VERBOSE=true`: cargo prints each `Dirty` crate and the file that made it so. |
| Every build, until 0.13.0-fsrs7: rslib's build script watches `out/buildhash`, which only Anki's own build writes; a missing watched file always counts as changed (`Dirty anki: the file .../out/buildhash is missing`) | `tools/sync.sh` writes it (the first 8 characters of `ANKI_COMMIT`), only when its content changes |

The app has a counterpart: until 0.13.0-fsrs7 the version was a global
compile definition, so a version bump recompiled borealis, litehtml, QuickJS
and the app (about two hours). Now only `settings.cpp` and `update.cpp` get it
(`app/CMakeLists.txt`).

When updating Anki (or the FSRS-7 fork's build):

1. Point `tools/env.sh` at the new commit and run `tools/fetch_anki.sh`, then
   rebase `patches/anki*.patch` onto it. If our `Cargo.lock` is dropped to
   start from Anki's, the scripts rebuild it and pin the vendored crates.
2. `bash switch/build_core.sh --check`: type-checks the Switch build without
   generating code. New dependencies that use something our libc fork lacks
   (build 118's `zip` 9.4 needed `O_NOFOLLOW`) show up here. After changing
   `patches/libc.patch`, run `switch/tools/vendor.sh apply libc`: the build
   uses `vendor/`, not the patch.
3. `bash switch/test_core_host.sh` (PC tree, about an hour after an update),
   then the probes in the same tree.
4. `bash switch/build_core.sh` and `bash app/build.sh` (Switch tree, about an
   hour after an update).

Running steps 3 and 4 at the same time doesn't help: the two builds compete
for the same 3.8 GB. Giving WSL more memory in `%UserProfile%\.wslconfig`
(`memory=6GB`, then `wsl --shutdown`) would allow `JOBS=4`.

When scripting a build from Windows, check that the output files are fresh,
not just the exit status, and from Git Bash run `wsl` with
`MSYS_NO_PATHCONV=1`: without it Git Bash rewrites `/mnt/c/...` paths, and
nothing runs.

## Layout

| Path | What |
| --- | --- |
| `anki_switch_core/` | Static library crate: C ABI over `anki::backend` (`src/lib.rs`, `include/`), POSIX shim (`shim/nx_posix.c`) |
| `targets/aarch64-nintendo-switch-newlib.json` | Target spec used instead of the built-in one (see below) |
| `vendor.lst`, `patches/`, `vendor/` | Upstream crates carried with Switch patches. `vendor/` is generated from crates.io + `patches/` |
| `tools/vendor.sh` | `apply` (regenerate `vendor/`), `save` (refresh patches after editing `vendor/`), `port` (new upstream version) |
| `tools/abi_check.sh` | Verifies the libc port against devkitA64/libnx headers (values, sizes, field offsets) |
| `tools/check_core.sh` | Lists symbols the archive needs that libnx/newlib/libgcc don't provide |
| `tools/c_has.sh` | Asks the Switch C headers whether a macro/type/function exists |
| `probes/` | Minimal crates/programs used to validate each layer |

## How the port works, and where it departs from the guide

**Target.** The built-in `aarch64-nintendo-switch-freestanding` target is
`no_std` by design (no `env`, not `unix`). The guide's patch to std's
`build.rs` (`tools/patch_rust_std.sh`) is applied as requested, but on that
target it only switches std into its Horizon (3DS) code, which then fails with
39 errors because libc has no newlib types for it. So the build uses
`targets/aarch64-nintendo-switch-newlib.json`: the same CPU, layout and
`os = "horizon"`, plus `env = "newlib"` and `target-family = ["unix"]`, which
is what devkitA64 actually provides. std is built from source (`-Zbuild-std`) on
the pinned nightly (`nightly-2026-09-15`). With `env = "newlib"`, std's
existing Nintendo+newlib clause already applies, so the guide's patch is
redundant for this target but harmless.

`tools/patch_rust_std.sh` also points std's own `libc` dependency (via
`rust-src/library/Cargo.toml` and its lockfile) at the vendored fork, because
`-Zbuild-std` ignores the application's `[patch]` table. `--revert` undoes it.

**Patched crates** (all keyed on `target_os = "horizon"` + aarch64, `cfg(libnx)`):

- **libc**: real Switch ABI in `src/unix/newlib/libnx/` plus `libnx` branches in
  the shared newlib module. libc's Horizon support described the 3DS (libctru);
  the Switch differs in `stat`, pthread types, BSD sockaddrs, `pollfd`, and 30+
  socket/netdb constants. 600 constants, 65 types and 55 structs are verified by
  `tools/abi_check.sh`.
- **mio**: a loopback-UDP **waker**. On Horizon, mio used a flag-only waker, so
  a thread blocked in `poll()` could not be woken, which stalls tokio's
  multi-thread runtime. libnx has no `pipe`/`eventfd`. Also: sockets are put in
  non-blocking mode (mio skipped this on Horizon), `sin_len`, no `FD_CLOEXEC`.
- **tokio**: no signal driver on Horizon (it needs `sigaction` and an AF_UNIX
  socketpair, so runtime creation would panic). `signal::ctrl_c()` returns
  `Unsupported`; Anki only uses it in the standalone sync server.
- **getrandom 0.2/0.3/0.4**: use the newlib `__errno` + `libc::getrandom` path
  that was limited to the 3DS.
- **ring**: use its ELF AArch64 assembly (`linux64`) on Horizon.

**C shim** (`anki_switch_core/shim/nx_posix.c`, compiled into the archive):
`getrandom` (libnx `randomGet`, ChaCha20 seeded from kernel entropy),
`sysconf` (cores from the process core mask, page size), `pread`/`pwrite`
(lseek-emulated, **not atomic**), `*at()` calls for `AT_FDCWD`/absolute paths,
`lutimes` (= `utimes`: no symbolic links on FAT/exFAT),
and `ENOSYS` for ownership, `chroot`, FIFOs, `pipe`, `fstatvfs`, `futimes`. It also
**replaces newlib's `stat`, `lstat`, `read`, `write` and `rename`** with POSIX
behaviour on top of Horizon's filesystem (`shim/horizon_fixes.h`):
- `stat`/`lstat`: libnx opens the file to read its size, and Horizon refuses to
  open a file that is open for writing (on device: `SQLITE_IOERR_FSTAT`, 1802).
  Falls back to the entry type (size 0, inode 0).
- `read`: Horizon fails reads at or past the end of file instead of returning 0
  (on device: `SQLITE_IOERR_CORRUPTFS`, 8458).
- `write`: past the end of file, the file is extended first.
- `rename`: Horizon won't rename onto an existing file; Anki's full download
  needs that. The old file is deleted first, so it's not atomic.

**Testing these on a PC:** `shim/horizon_emu.c` is an `LD_PRELOAD` library that
makes Linux behave like Horizon for these calls and layers the same fixes on top.
`switch/test_core_host.sh` runs the API tests plainly, under emulation with the
fixes (must pass), and without them (must fail; it reproduces 8458).

For the same reason, backups are made by `Collection::export_colpkg` after the
collection is closed, not by `maybe_backup()` (which reads the open database).

**SQLite** (bundled, via `LIBSQLITE3_FLAGS` in `build_core.sh`):
`SQLITE_OMIT_WAL`, `SQLITE_MAX_MMAP_SIZE=0` (Horizon has no `mmap`), so Anki's
`journal_mode=wal` falls back to a rollback journal, which is the guide's
recommendation for the SD card anyway. `SQLITE_TEMP_STORE=3` (no `/tmp`), no
loadable extensions. The default VFS is `ankinx` (`shim/sqlite_vfs.c`): the
lock-free `unix-none` VFS (libnx has no POSIX file locks and only this process
opens the collection), plus one fix-up. A build without WAL rejects files whose
header says WAL (bytes 18 and 19 = 2) as "file is not a database" (error 26).
That is how AnkiWeb sends the collection on a full download, and how Anki
desktop leaves collection.anki2. So reads of the main database report those
bytes as 1 (rollback journal), which is what `journal_mode=delete` would write.
This is safe because a WAL file left beside such a collection is never read:
Anki checkpoints on close, and downloads come without one.

**Files open for writing can't be opened again on Horizon** ("target
locked"), not even for reading or deleting. No shim can fix that, so code must
close a file before opening it again. Anki's `Collection::full_download` breaks
this rule: it writes the download through a second handle to a temp file it
keeps open. So `api.rs` has its own `full_download` that opens and closes the
file at each step. `horizon_emu.c` applies this rule in both of its modes.

**Media is spread over folders** (`shim/nx_media_shards.c`, `media_shards.h`).
Anki keeps all media in `collection.media`, and on FAT32 a folder holds 65,536
entries, of which a long file name takes several: about 17,000 media files
fill it, and creating the next one fails with "No such file or directory". So
the SD card's entry in newlib's device table is replaced by a copy that keeps a
new file `collection.media/NAME` in `collection.media.d/XX/NAME` (256 folders,
by a hash of the name). Files already in `collection.media` are found there,
and listing it gives both. Everything above (Anki, SQLite, `fopen` in the app)
still sees one folder. To take the media to a computer, move the files of
`collection.media.d/*/` back into `collection.media`.

The same layer keeps **names that aren't plain ASCII in ASCII**: the console
refuses to create some of them (seen with `～円_g.opus`, again as "No such file
or directory"). Such a name is stored as `^u^` followed by the name with each
non-ASCII character as its Unicode number (`^hhh`, `^uhhhh` or `^vhhhhhh`) and
`^` as `^^`, so that file is `^u^^uff5e^u5186_g.opus` on the card; listings
give the real name back. This applies to new files in `collection.media.d` and
`media.trash`; files already on the card under their own names stay so. A
computer needs these renamed back as well as moved. The tests in
`shim/test/` run this code on a PC behind a stand-in SD card
(`test_core_host.sh`, step 0).

**Anki itself** is patched by `patches/anki-rwkv.patch` and
`patches/anki.patch`, applied in that order to the build tree's copy by
`tools/sync.sh` (`ANKI_PATCHES` in `tools/env.sh`).

`anki-rwkv.patch` is RWKV without the desktop's Python: the Rust driver
(history replay, scoring, Curve intervals, the state file) first written by
[kuma3-anki-core](https://github.com/Pedrubik2000/kuma3-anki-core) for
AnkiDroid, which we now carry and merge with each fork release ourselves,
plus our changes (the FSRS-7 repair made callable, as AnkiNX opens
collections without Anki's backend; answers fed to the model state; the
state file closed before it is renamed; `set_rwkv_instant_unavailable`). It
is `git diff <ANKI_COMMIT> ankinx -- rslib proto ftl/core Cargo.toml
Cargo.lock` of our branch in `source_code/ankinx-anki`; how to take a new fork
release is in `docs/fsrs7-plan.md`.

`anki.patch`: the media sync records downloaded files
after every zip (25 files at most) instead of once per batch of server changes
(up to 1000 files). On the console a batch can take many minutes, and a sync
cut short (app closed, sleep, connection lost) started the whole batch again,
so a large collection could stay on the same batch forever.

**Threads and memory.** libnx gives threads 128 KiB of stack by default, and
borealis' task thread (`brls::async`) uses that default for the API calls it
makes. `examples/sync_probe.rs` makes its calls from a thread that size, and
login, sync and full download fit. Tokio workers and the media sync thread use
Rust's 2 MiB default. Memory is tight in applet mode (launched from the Album),
and a failed allocation aborts the app, so avoid fixed reservations: a build
that ran every call on its own 8 MiB-stack thread crashed at startup on
hardware.

**Thread-locals.** rustc can't use native TLS on this target, because devkitA64
reads the thread pointer its own way (`has-thread-local: false`). So every Rust
`thread_local!` is a pthread key. libnx has about 27 TLS slots, shared with C
code, and Anki plus tokio and the other crates need more than that. On
hardware, std aborted with "out of TLS keys" when loading a real collection and
when syncing (crash reports showed `abort` under `sync`). The libc fork maps
Rust's `pthread_key_*` to `nxshim_pthread_key_*` in `shim/nx_posix.c`: one
libnx slot holding a growable per-thread table. C code keeps libnx's own keys.

**Rebuilding std after libc fork changes.** `-Zbuild-std` treats std's
dependencies like registry crates and doesn't notice edits to the fork, so std
kept a libc compiled hours earlier. `build_core.sh` therefore hashes the fork
and, when the hash changes, deletes libc's build units, which forces libc, std
and everything above them to recompile. Check with `aarch64-none-elf-nm`: no
Rust object may reference `pthread_getspecific` directly.

**Panics** abort on the Switch (`panic=abort`) and only show "The software was
closed because an error occurred". Once `init` has run, the panic message is
first appended to `crash.log` in the data folder (`/switch/ankinx/crash.log`).

**Live sync check:** `examples/sync_probe.rs` runs login, sync and full
download against a real AnkiWeb account, from a thread with a 128 KiB stack as
on the Switch. Credentials come from `ANKIWEB_USER`/`ANKIWEB_PASS`; run it with
`LD_PRELOAD=horizon_emu.so` to emulate the Switch's filesystem.

**TLS.** rustls with the bundled Mozilla root store (`webpki-roots`) instead of
the guide's curl/mbedtls: the backend's HTTP stack (reqwest) is pure Rust, and
Horizon exposes no OS certificate store to homebrew. switch-curl and
switch-mbedtls remain installed for the frontend if it needs them.

**Translations.** `tools/fetch_ftl.sh` fetches `ftl/core-repo` and `ftl/qt-repo`
at the commits the pinned Anki source (`tools/env.sh`) records; source archives
and shallow clones ship them empty.

## JSON API for the frontend

`ankinx_call(cmd, json)` / `ankinx_free` (`anki_switch_core/src/api.rs`) is what
the AnkiNX app uses: the library owns the `Collection` and mirrors Anki's own
backend (reviewer queue, `backend/sync.rs`). The commands cover profiles,
backups and Check Database, the deck tree and overview, studying (`next_card`
with rendered HTML/CSS, counts, interval labels and sound tags; `answer`,
`undo`, `redo`, card actions, card info, custom scheduling states), deck
options and presets, custom study, the browser, statistics, sync and media
sync, updates and Memory Forest; the `match` in `api.rs` lists them. Beside
it: `display_order.rs`, `easy_days.rs` and `presets.rs` (the desktop deck
options page's logic), `scheduling.rs` (custom scheduling), `math.rs` and
`mhchem.rs` (LaTeX → Typst → SVG), `occlusion.rs`, `forest.rs` and
`weather.rs` (Memory Forest), `update.rs` (GitHub releases).

`bash switch/test_core_host.sh` runs `tests/api.rs` on the Linux host, plainly
and under the Horizon filesystem emulation. `examples/` has the probes and
generators: `sync_probe` (live AnkiWeb), `api_bench`, `make_sample` and
`make_test_deck` (collections for the preview and the test deck),
`make_forest_history`, `forest_dump` and `weather_probe` (Memory Forest). The
older `anki_backend_*` protobuf functions are still exported.

## Known limits

- The app must initialise sockets **before** any backend call that starts
  the async runtime (the mio waker binds a loopback UDP socket); borealis'
  `switch_wrapper.c` does.
- `pread`/`pwrite` are not atomic (no current caller depends on that).
- `rename` over an existing file deletes it first, so it isn't atomic
  either; a file open for writing can't be opened again (see above).
- No WAL: the rollback journal is used, and WAL headers are read as
  rollback (see SQLite above).
