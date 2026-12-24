# FSRS-7 and RWKV

The FSRS-7 edition, built on the `experimental/fsrs7` branch: what it is,
how it works now, and how it got there (History, at the end).

## How the edition relates to main (decided 2026-11-21)

- **main stays on official Anki** (the build most users get: official Anki
  and AnkiDroid). The **FSRS-7 edition** (this branch) is a permanent second
  line on JSchoreels/anki, not something to merge into main.
- **Features that work on official Anki go to main**; the branch keeps only
  the fork layer (the pin, the RWKV patch, RWKV and FSRS-7 options, fork-only
  settings such as review fuzz, the load balancer switch and the intraday
  order).
- **Merges go one way, main → edition**; the edition is released after each
  main release with the same number (0.12.0, then 0.12.0-fsrs7). Files both
  have (deck options, presets, display order, easy days) keep the edition's
  fuller version in those merges.
- **Revisit when official Anki ships FSRS-7**: FSRS-7 then comes to main and
  the edition is RWKV only.

## Why

FSRS-7 (fsrs-rs 7.0.0) is out, but official Anki won't ship it for a while.
[JSchoreels/anki](https://github.com/JSchoreels/anki) is an unofficial fork of
Anki 26.09.4 that already schedules with FSRS-7 and adds RWKV, a neural memory
model with two schedulers: **RWKV-Curve** (due dates from the predicted
forgetting curve) and **RWKV-Instant** (picks the review cards with the lowest
predicted recall right now). Desktop users of the fork sync with AnkiWeb, so
AnkiNX has to read and keep their presets and FSRS-7 memory states correctly,
and ideally schedule the same way.

[kuma3-anki-app](https://github.com/Pedrubik2000/kuma3-anki-app) (AnkiDroid on
the fork) shows how this works on a handheld; its RWKV notes (`RWKV.md`) are the
reference for the parts below that it already solved.

## Source

`tools/env.sh` pins the fork: `ANKI_DIR=anki-fsrs7`, `ANKI_REPO`
(JSchoreels/anki), `ANKI_COMMIT` (the tag `26.11b1+fsrs7.build.127`; on the
`fsrs7-next` branch, the fork's main after it, until its next release).
`tools/fetch_anki.sh` puts it, unmodified, in `source_code/anki-fsrs7` and
fetches its translations (the fork's own `anki-core-i18n`). `tools/sync.sh`
applies `ANKI_PATCHES` to the copy that is built: `anki-rwkv.patch` (RWKV's
Rust driver and our changes, below), then `anki.patch` (media sync, shared
with main).

## What runs where

| Part | Desktop fork | AnkiNX |
| --- | --- | --- |
| FSRS-7 scheduling, memory states, state repair after sync | Rust (rslib, fsrs-rs) | the same Rust |
| FSRS optimizer (FSRS-6 and FSRS-7 parameters) | Rust | the same Rust, on the console's CPU (`src/optimize.rs`) |
| RWKV engine (inference, model state, NEON kernels) | Rust (`rslib/src/rwkv`) | the same Rust |
| RWKV orchestration: replay history, score queues, Curve intervals | **Python** (`qt/aqt/rwkv_scheduler.py`, ~30k lines) | Rust driver in `anki-rwkv.patch` (from kuma3's `offline*.rs`), started by `src/rwkv.rs` |
| Deck options | Svelte web page | native screen (no browser engine) |

## How RWKV runs

**Since build 124 (2026-12-08) we merge the fork ourselves; kuma3 is no longer
followed.** Our repository is `source_code/ankinx-anki` (not in this repo; its
only remote is the fork), branch `ankinx`. It began as kuma3's `rwkv` branch at
6cabf0267 (fork build 123 + kuma3's RWKV driver), our AnkiNX commits
cherry-picked on it, then fork build 124 merged by us. To take a fork release:
`git fetch --filter=blob:none origin tag <tag> --no-tags`, `git merge <tag>` on
`ankinx`, set `ANKI_COMMIT` in tools/env.sh to the tag's commit, regenerate
`switch/patches/anki-rwkv.patch` with `git diff <ANKI_COMMIT> ankinx -- rslib
proto ftl/core Cargo.toml Cargo.lock`, then `tools/fetch_anki.sh` and the host
tests. The patch itself is the durable record: applied to the pinned tag it
recreates the branch's tree.

Build 124 merge notes:
- The fork rewrote the RWKV history reader (two plain queries joined in Rust,
  a per-card variant) as kuma3 had; the fork's version is kept, kuma3's
  read/walk split stays around it (the driver reads under the collection and
  walks on its own thread), a single card's history reads through
  `rwkv_historical_review_rows_for_cards`, and the replay stamp's revlog count
  is its own query.
- Presets of the replay come from each card's home deck (the fork's way);
  kuma3's per-deck shortcut is gone.
- Since build 122 an RWKV-Instant preset without scores waits for them (no
  reviews). AnkiNX calls `set_rwkv_instant_unavailable` (our patch) with
  whether RWKV is off for the open collection (no models, not enough memory,
  a failed start or build): then such a preset schedules with its FSRS
  version, as before. (Not the registered model: it outlives the collection.)
- "Precompute next card" is off by default since build 122. The console
  follows the preset, as the desktop does: a full re-score after each answer
  is ~0.6 s on a PC for ~3,000 cards but ~3.2 s on the console. So the study
  screen times RWKV's part of each answer's wait for the next card
  (`next_card` returns the preset's `rwkv_instant` options and `queue_ms`,
  plus any background re-score the answer waited for; not the card's
  rendering) and, when 2 of the last 3 waits were 1.5 s or more,
  offers to turn on Precompute next card in the preset (it syncs), and if
  still slow afterwards, the approximate queue updates, saying what each
  changes (util/rwkv_speed; Settings can turn the offer off). Each offer comes
  once per session; the average it quotes is that of the slow waits.
  (0.13.2-fsrs7 asked for 3 in a row; with Precompute on, an answer before
  the background re-score ends makes every other card wait, so that never
  came. Since 0.13.3-fsrs7, 2 of 3.) The offer's text uses
  `app::longTextDialog` (borealis' text dialog puts long text on one line).
  No console-only override of the preset's options: the user wants the
  console to follow the desktop's settings.


Next release (fork build 127, prepared from 2026-12-14 on
`ankinx-next` / `fsrs7-next` before the fork tagged it). The fork released
build 125 with session-input models (Small sm195th + sm205sio, Tiny sm217tth
+ sm217tio), then withdrew it: an RWKV-Instant user saw nearly the whole deck
due, the count changing after each restart. Build 126 (fork main 98489228f,
merged here before its tag) restores build 124's models while the fork
investigates; the session-input models stay loadable by key only. So the
edition bundles sm118 + sm113 and sm130th + sm130io again. The driver
changes below stay: the old models never read show times.
- Merge conflicts: the fork moved most tests into their own files (our test
  changes were moved with them), rewrote bulk replay (its `run_module` and
  layer plans replace our `ModuleWork`; our state maps' take/put and the
  replay timing logs stay) and moved RWKV scores to
  `collection/rwkv_scores.rs`. Our test that the Big curve ignores ahead
  logits is gone: the fork's Big app curve uses them (Big isn't bundled).
- The new models read six session inputs (SM179) from show times. Our
  driver gave answers and queries none. As on the desktop (rsbridge
  `fill_live_show_times`), answers now carry review id minus duration (a
  live answer: now minus duration) and predictions' queries the current
  time; the workload simulation's queries none, as the desktop's.
- A pair's Instant-Only weight is now the fork's `instant_ensemble_weight`
  for the two models (named by their folders): 0.69 for sm130th + sm130io
  (0.68 for sm217tth + sm217tio).
- The state file is keyed by the weights, so a model change rebuilds it
  once, as on the desktop.
- Build 126 also uses the question's start as the show time of the current
  card's predictions (77acb51ce) and the answer time minus the capped
  duration for answers. Ours already did: the console works out the buttons
  when the question is shown, and answers come from the review log, whose
  duration the core caps.
- Parity with the desktop (2026-12-15, `tools/rwkv-parity`,
  `examples/rwkv_parity.rs`): counts, scores and buttons match. The desktop
  skips the default minimum of intervening reviews (its reviewer reads the
  legacy preset, where defaults are stored as 0): JSchoreels/anki#38. Ours
  follows the setting.
- Comes with the merge, no AnkiNX change: faster, smaller replays (the
  fork's bulk replay), the RWKV-Instant review-limit increase in Custom
  Study keeping progress toward the minimum, and the congratulations screen
  using the deck list's counts (602c8d2a); deck-specific and Today-only
  minimum reviews set on the desktop are kept by console saves (they travel
  with the deck's limits, which `presets.rs` passes through).
- rslib tests on the merge: 12 expected failures. WAL (our SQLite omits it):
  `retrievability_cache_relocation_preserves_wal_predictions` and the fork's
  new backup tests, which checkpoint the WAL (AnkiNX writes its own backups,
  `write_backup` in api.rs). `rwkv_rebuild_matches_regular_replay_at_each_checkpoint`
  needs the fork's default `rwkv-sm40` feature, off in our branch.
- The fork tagged build 126 (2026-12-17) on 98489228f, the commit already
  merged and pinned: no further merge, and the patch is unchanged.
- Build 127 (fd2ec2dba, 2026-12-17) merged 2026-12-21: calibration progress
  and its fold query, and the desktop's beta updates; nothing the console
  uses. Our `rebuild_fsrs_review_retrievability_cache_with` (optional
  validation folds) now reports the fork's per-preset progress.
- Released as 0.13.9-fsrs7 on 2026-12-21.

0.13.10-fsrs7 (the fork's main, not yet in one of its releases):

- 2f90ae926 (2026-12-21, after build 127): the minimum of intervening
  reviews only applies on the study day of the card's last answer; the
  minimum time still carries over. Before, a deck (with its subdecks) of no
  more review cards than the minimum could stay blocked for good in
  RWKV-Instant (JSchoreels/anki#42). The desktop now applies the default of
  5 too (#38); our layer reads the preset itself and always did.
- Our layer kept each deck's scored cards with their old desired retention
  after the deck options were saved, until the collection was reopened (in
  every edition release so far). Saving them now clears those scores.

0.13.11-fsrs7 (the same fork commit):

- `Collection::rwkv_offline_stop`: closing the app ends a replay under way
  (a flag `rwkv/bulk.rs` checks between pieces of work) and joins its
  thread. A worker left running crashed once the app's code was gone.

0.13.12-fsrs7 (the same fork commit):

- RWKV starts when a preset begins to use it (deck options saved, or a sync),
  not only when the collection opens, and loads the Curve model when
  RWKV-Curve joins presets that used only RWKV-Instant.

In the core (`switch/anki_switch_core/src/rwkv.rs`): after a collection
opens (and after a full sync), if presets use RWKV (set on the desktop:
AnkiNX never turns it on), RWKV starts with the bundled models after checking
the memory free. Models (`app/resources/rwkv`, the desktop's since build
118, restored in build 126): Small, the default, sm118 + sm113; Tiny
sm130th + sm130io (Deck options › RWKV ›
Advanced, kept per console like the desktop's per-profile setting); states
`compact_lowrank`, the desktop's default. The state file sits next to the
collection, so a start only replays newer reviews; leftover temporary saves
are removed at start. `rwkv_status` reports loading progress, ready, or off
with a reason. `core.log` beside `ankinx.log` (the previous run's kept as
`core.old.log`) is written line by line, so it can be read while the app
runs: memory (the malloc heap), sizes, timings, the driver's own lines.

### Measured on the console (2026-11-20)

8,921 cards, 75,625 reviews (500 days, `make_forest_history`), presets on
RWKV-Instant + Curve, Tiny model, full-memory mode (heap ~2.9-3.0 GB):

| | |
| --- | --- |
| history read at start | 0.44 s |
| full replay (own thread; FSRS meanwhile) | 123-126 s (PC: ~12 s) |
| heap: start / peak while replaying / after | 150 / 410-509 / ~290 MB |
| state file | 61 MB (~7 KB per card) |
| scoring the review queue (3,600 cards) | 3.6 s |
| an answer into the model state | 1 ms |

RWKV-Instant picks the reviews (200 due per deck, the daily limit, where FSRS
showed 0). Synthetic histories must not have reviews dated in the future: an
answer then isn't the newest review, and RWKV takes the history as changed and
replays it all.

**Re-scoring the queue after answers.** The desktop fork re-scores the
RWKV-Instant queue after every answer ("Update the RWKV queue every 1
answers"), and by default does it in the background: "Precompute next card
before this card answer" (on by default) shows the next card from the scores
as they were and updates them afterwards ("faster, approximate queue updates",
which recheck only the likeliest next cards, are opt-in). kuma3 doesn't read
that option: it always re-scores before showing the next card, the desktop's
behaviour with precompute off: 3.7 s of waiting per card on the console. The
patch implements the desktop's default: an answer leaves a due re-scoring
pending, the next card comes at once (the answered card's own score patched),
and the study screen has the queue re-scored while that card is shown
(`rwkv_refresh`). With precompute off, or when the queue ran out, the next card
waits, as before; the other options apply as synced. An answer that comes
before the re-scoring is done waits for its end. (kuma3 is a port, not the
reference: its choices are checked against the desktop fork's code.)

Both sizes on the console, same collection, precompute (default settings):

| | Tiny (sm106 + sm101) | Small (sm92 + sm98) |
| --- | --- | --- |
| full replay | 123-126 s | 139 s |
| start from the state file | 3.1 s | (to measure) |
| heap after loading | ~240-290 MB | ~340 MB |
| an answer (into the model state, its score patched) | ~20 ms | ~25 ms |
| background re-scoring of 6.5k cards after each answer | 3.8 s | 5.0 s |

At a normal pace (7-9 s per card) the re-scoring is done before the next
answer with either size; answering faster waits for it (with Tiny, cards came
every ~5 s at most). Whether Small predicts better than Tiny is not something
we measured; the sizes' comparisons we have are kuma3's.

### Big model: tried and dropped (2026-12-08)

Pair: "legacy" (`RWKV_trained_on_5000_10000.bin` with its time head) + sm99;
the offline engine recognises Big from the file, and `model_kind` "sm72"
works. On the console, Default profile (8.9k cards, 76k reviews):

| | Small | Big |
| --- | --- | --- |
| first start (full replay) | ~2.5 min | 13.5 min (809 s) |
| start from the state file | | 13 s |
| heap after loading | 206 MB | 331 MB |
| state file | | 83 MB |
| re-score per answer (6.5k-card queue) | ~1.5 s | ~17.5 s (14 s precomputed) |
| .nro size | | +23 MB |

The user dropped it ("é muito lento"); 0.13.3-fsrs7 ships Small and Tiny
only. Don't propose it again without a much faster engine.

### At start

- The opening splash does **not** wait for RWKV: it waits for the deck list
  (loaded before the opening sync starts, so it is there whatever the sync
  takes), the sync and the forest, 10 s at most. RWKV replays in the
  background; the deck picker polls `rwkv_status` every 0.5 s while it loads (progress in
  the log) and refreshes the list when ready, so the counts can change
  once after the splash (the user is fine with that: what must not happen
  is the table itself coming in after it). From the state file the model
  is built in ~5.5 s, but the core answers one call at a time, so "ready"
  reaches the deck picker after the sync, the forest and RWKV's first deck
  count (~3 s): ~10 s on the test console. Decks without RWKV study at
  once; an RWKV deck opened before then shows a wait with progress and
  starts by itself. A changed model (Deck options › RWKV › Advanced)
  replays the whole history at the next start, so that wait can be
  minutes long.
- The "RWKV is off" notice goes through `app::notify`, so it shows once the
  splash is gone.
- Memory given to homebrew depends on how the menu was opened: ~3 GB in
  title mode, 304 MB in applet mode, where RWKV refuses to start (reason
  "memory"). Console tests of RWKV need the menu opened in title mode.

### The heap after a full replay (2026-12-11)

A full replay (no `collection.rwkv-offline`, ~45 s with the CPU boost) makes
hundreds of MB of short-lived allocations in newlib's malloc, the one heap
the whole app shares. Afterwards that heap stays slow until the app quits:
a malloc/free loop took 17.5 ms instead of 10.5 ms. Memory Forest, which
draws in software on the CPU, took 31.8 ms of CPU per frame instead of 13.4,
and rebuilt its scene in 12.3 s instead of 0.35 s. A relaunch was normal
again, so heat and clocks weren't the cause, and builds without the boost
showed the same. Studying from the state file doesn't churn the heap enough
to matter.

**Done (option 1): the forest keeps off the shared heap.** Its QuickJS
runtime has its own TLSF heap (`app/src/forest/js_pool.cpp`, TLSF pinned in
`app/library/PINS`), taken from malloc in 4 MB chunks up to the runtime's
limit and given back when the forest closes. `PixelCanvas` reuses its
scratch buffers and parses colours without the heap. On the PC bench, a
frame went from ~250 JS and ~700 C++ allocations to none, with
pixel-identical output in every scene. Card scripts, SQLite and the
interface still use the shared heap.

**For later (option 2): a heap of RWKV's own.** A `#[global_allocator]` in
the core (talc or similar) that serves only RWKV's work, from big chunks
taken from newlib, would keep the churn off the shared heap altogether and
protect everything (the interface, card scripts, SQLite, the forest).
Costs: Rust's allocator is global, so it needs a thread-local or per-thread
switch to send only RWKV's threads (the driver and its rayon workers) to
that heap, and frees from other threads must still find the right heap. That
heap keeps its peak (~300 MB after a full replay, more with Big) for the
session unless chunks can be returned once empty. Worth it if another part
of the app is found slowing down after a replay.

## Status (2026-12-08): 0.13.3-fsrs7 (pre-release)

The edition is released after each main release (main 0.12.5 → 0.13.3-fsrs7);
since 0.13.0 its numbers are its own (see the changelog).

- **0.12.0-fsrs7**: the edition's own updater (newest `-fsrs7` release with
  `AnkiNX-fsrs7.nro`, never the regular build).
- **0.12.1-fsrs7**: main's Simplified Chinese and hiragana keyboard.
- **0.13.0-fsrs7**: fork build 118 (Anki 26.11b1): its new Small and Tiny
  models, suspended cards as new cards, gather by note field, new cards
  before RWKV-Instant's minimum reviews, `type:ci`, finer easy days.
- **0.13.1-fsrs7**: main's Memory Forest 1.8.
- **0.13.2-fsrs7**: fork build 124, merged by us (kuma3 no longer followed);
  Precompute off by default as on the desktop; the slowness offer; FSRS
  reconciled after sync.
- **0.13.3-fsrs7**: main's opening splash (dialogs and notices wait for it),
  the readable slowness offer, its 2-of-3 rule. Big tried and dropped.

Open: Tiny and "one model" against the desktop; the safeguards deferred
below; JSchoreels/anki#30's questions on drift after desktop answers.

## Risks

- **Memory**: RWKV keeps a state per card and note (Tiny ~5 KB, Small ~7 KB at
  the default precision). Fine for tens of thousands of cards in full-memory
  mode; applet mode has far less.
- **CPU**: the optimizer and a full RWKV replay are heavy on four 1 GHz A57
  cores; both need progress, cancel, and to run off the UI thread.
- **Moving target**: the fork releases often; pin, and update deliberately.

# History

The plan as written on 2026-11-20, the merges before build 124, and the
status notes of the first releases. Kept for the reasons behind decisions;
names and numbers here may be out of date.

## Phases (all done)

### 1. Build on the fork

- Core crate (`switch/anki_switch_core`) builds against the fork for the host
  and the Switch; dependency bumps: rusqlite 0.41, libsqlite3-sys 0.39,
  zip 9, zstd 0.14; `Cargo.lock` seeded from the fork's.
- Adapt our API to rslib changes (new `UpdateDeckConfigsRequest` fields, new
  `FsrsMemoryState` fields in custom scheduling, etc.); host tests pass.
- Check on the console: open, review, sync with a collection that the desktop
  fork has used (FSRS-7 presets, `s_int`/`s_fast` repaired after sync).

### 2. FSRS-7 in the app

- **Deck options › Scheduler**: FSRS-6 / FSRS-7 per preset (the fork's model:
  `fsrs_version`; RWKV choices shown once phase 3 works), desired retention,
  parameters (shown, reset to defaults), **Optimize** this preset on the
  console, and the FSRS-7 options: include same-day reviews when optimizing,
  same-day (re)learning steps, skip the learning queues, minimum interval.
- **Card info**: FSRS-7 rows the backend provides (`extra_rows`).
- **Custom scheduling** (`scheduling.rs`): carry the new memory-state fields.
- Presets set to RWKV on the desktop: keep the setting, schedule with their
  FSRS due-date scheduler, and say so in Deck options until phase 3.

### 3. RWKV (secondary)

- Start from kuma3's offline layer: `rslib/src/scheduler/rwkv/offline*.rs`
  (~235 KB of Rust: history replay, scoring, Curve intervals, the state file,
  workload simulation) in
  [kuma3-anki-core](https://github.com/Pedrubik2000/kuma3-anki-core) `rwkv`.
  As of 2026-11-20 that branch is the fork at 2026-11-14 (build 115) plus 124
  commits in 87 files, 22 commits behind our pin, and already handles Big,
  Small and Tiny. Either build from it (pin it in `tools/env.sh` once it has
  merged the fork's newer commits) or carry its rslib changes as our patch;
  decide by how much of it is Android-only.
- Ship the **Tiny** model by default (smallest state per card, NEON path), Small
  as an option; models go in romfs. (Done the other way round: **Small** is
  the default, as on the desktop, Tiny the option. Big: tried and dropped,
  below.)
- State file next to the collection, so a start only replays newer reviews.
- Measure on the console: full replay time, memory per 10k cards, the time
  added to building a queue and to each answer. Decide defaults from that.

## Merges before build 124

Build 118 (2026-11-30): kuma3's `rwkv` branch merges build 118 itself
(d4f47c2), so our commits are cherry-picked on it (kuma3 branch
`ankinx-merge-118`, patch `git diff 595ad7fb6 HEAD -- ...`). Dropped: the
reset-lookup guard (the fork's #31 fix replaces it) and the merge fix (now
upstream). Models: Small sm118 + sm113, Tiny sm130th + sm130io; states
`compact_lowrank`, the desktop's default. 


- **Source**: kuma3's `rwkv` branch (a8cf880) merged with our fork pin, carried
  as `switch/patches/anki-rwkv.patch` (applied before `anki.patch`, see
  `ANKI_PATCHES` in `tools/env.sh`). The merge lives on a local branch of a
  clone of kuma3-anki-core (`source_code/kuma3-anki-core`, branch
  `ankinx-merge`); the patch is `git diff <ANKI_COMMIT> HEAD -- rslib proto
  ftl/core Cargo.toml Cargo.lock`. Conflicts: answering (kuma3's Curve
  intervals and add-on retention rules on top of the fork's
  `next_answer_states`), FSRS repair and preset helpers (both kept). Our
  commits on top of the merge:
  - the FSRS-7 repair made callable (AnkiNX opens collections without the
    backend, which runs it on open and after a full sync);
  - undoing a non-answer op (bury, suspend, set due) shows the restored card
    first again, and an op that changes the shown card ends kuma3's keeping
    it first (it compared whole-second mtimes);
  - the state file closed before it is renamed (Horizon refuses to rename an
    open file: every save failed with EIO), with the failing step in errors;
  - `answer_card_updating_rwkv`: the backend's AnswerCard (answer, then the
    answer into the model state) for direct callers; without it every answer
    in AnkiNX made the next queue build replay the whole history.
- **AnkiNX** (`switch/anki_switch_core/src/rwkv.rs`): after open (and a full
  sync), if presets use RWKV (set on the desktop: AnkiNX never turns it on),
  start kuma3's prepare with the bundled models (`app/resources/rwkv`: Tiny
  sm106/sm101 by default, Small sm92/sm98 with `"rwkv_size": "small"` in
  settings.json), after checking the memory free; `rwkv_status` for the app,
  which polls it while loading, logs it, and refreshes the deck list when
  ready. Leftover temporary saves are removed at start.
- **Logging**: `core.log` next to `ankinx.log` (the previous run's kept as
  `core.old.log`), opened and closed for each line so it can be read while the
  app runs: memory (the malloc heap: libnx reserves it all at startup, so
  Horizon's own counters always show the process full), sizes, timings,
  kuma3's own lines (history read, runtime built, queue scores, each answer).

## Status (2026-11-21): released as 0.11.1-fsrs7 (pre-release)

- **Display order** (`src/display_order.rs`, the desktop's DisplayOrder.svelte):
  gather and sort orders (sort orders the gather order disables are left
  out, and reset as on the desktop), new/review, interday and intraday
  learning/review order, review sort order (FSRS's own entries with FSRS).
  The intraday order is the fork's: kept in the preset's extra JSON
  (`jschoreels.deckoptions.intraday_learning_mix`, older switch removed).
- **Easy days** (`src/easy_days.rs`, EasyDays.svelte): load balancer and
  review fuzz switches (collection-wide), each weekday as Minimum /
  Reduced / Normal (the desktop's slider steps), fuzz base and factors
  (collection-wide, percent as on the desktop), the fuzz preview (default →
  current), the "no normal day" and "not rescheduled" warnings.
- **Presets** (`presets::action_request`, ConfigSelector + SaveButton):
  choose the deck's preset among all (desktop's list and entries), add,
  clone, rename, remove (default refused; full-sync warning; the deck gets
  the preset before it), save to all subdecks.
- **Freeze on a real collection (fixed)**: opening (or switching to) a
  66k-card profile froze the console, HOME slow or frozen. RWKV's start looks
  up a per-card `rwkvHistoryReset_<id>` config key twice per card; a miss
  lands next to the neighbouring key, and config is WITHOUT ROWID, so an
  `sm20_state` of 195 KB (an old desktop add-on's leftover data) was read in full on every miss: 9.6 s on
  a PC, minutes on the console, starving the system (Horizon doesn't
  time-slice equal priorities). The lookup now runs only when a reset key
  exists (`anki-rwkv.patch`): history read 9,620 → 181 ms, same queue and
  buttons. The desktop fork has the same lookup: reported, JSchoreels/anki#31.
- Checked on the console: Deck options rows, profile switch and
  restart on the 66k-card profile (no freeze). Deferred (user): Tiny and "one
  model" against the desktop;
  safeguards (RWKV's start off the open path, a start that never finished
  skips RWKV next time, a way to keep RWKV off on a console).

## Status (2026-11-21): released as 0.11.0-fsrs7 (pre-release)

Checked on the console against the desktop fork (build 26.9.4), with the
answer side shown on the desktop (it applies RWKV-Curve in
`_answerButtons`), on an 8,921-card / 75.7k-review collection:

- **RWKV (Small, two models)**: same next card and the same buttons as the
  desktop; reviews answered on either side sync with the intervals shown;
  the console's state after its own answers equals a full replay of the
  synced history (checked against a fresh download replayed on a PC). The
  desktop's predictions after a sync stay stale until it restarts
  (reported: JSchoreels/anki#30).
- **FSRS-7**: same cards and buttons (same-day hours included) both ways;
  Hard/Easy/Again from the console arrive with the shown intervals.
- **Optimize**: current parameters score the same; the optimized ones differ
  in the 4th decimal between the console (ARM) and a PC (x86), each
  deterministic.
- **Console**: first replay 142 s (Small) / 128 s (Tiny), later starts
  ~15 s from the state file plus the new reviews; heap under 330 MB; the
  study gate and model change work.
- **Next round**: Display order and Easy days sections, switching presets,
  Tiny and "one model" against the desktop.

## Status (2026-11-20)

- **Phase 1 done** except the console check: the core builds for the Switch
  from the fork (0 missing symbols) and the app links; host tests pass on
  Linux and under the Horizon emulator. Lockfile pins that keep the Switch
  build working: socket2 0.6.5 (0.6.3 lacks Horizon), tempfile 3.21.0 +
  rustix 1.0.8 (rustix 1.1 needs `dirfd`). The fork's new `tar` dependency
  (desktop updater) needed `futimes`/`lutimes` in our libc port and shim.
- **Phase 2 mostly done**: deck options show and change the FSRS version, reset
  parameters, the same-day minimum interval and the two collection-wide
  FSRS-7 options; saves keep the desktop's collection-wide settings
  (`presets.rs`); custom scheduling carries the fork's new fields both ways
  (`scheduling.rs`, `app/js/src/scheduling.js`). RWKV presets show a note and
  are scheduled with their FSRS version (tested: their reviews still show).
- **Optimize on the console** (`src/optimize.rs`; API `optimize`,
  `optimize_status`, `optimize_cancel`, `set_deck_options {apply_optimized}`):
  the fork's `ComputeFsrsParams`, started as its deck options page starts it
  (the preset's search or its own, FSRS version, relearning steps within a
  day, ignore-before date, health check, the FSRS-7 options "same-day
  reviews" and "scheduling penalties" kept in the preset's extra JSON as the
  fork keeps them, dynamic desired retention when on). It runs on its own
  thread, which has the collection meanwhile (Anki opens it in exclusive
  mode: there can't be a second connection); every other call gets "busy".
  Cancel sets Anki's abort flag, again on each poll since the optimizer
  clears it when it starts. Not while the media sync runs: both report
  through the collection's one progress. When the parameters changed, the
  current and optimized ones are evaluated (`EvaluateParamsLegacy`: log loss,
  RMSE) and the user chooses, as on the desktop; applying saves through
  Anki's update (memory states updated). A new dynamic-retention calibration
  with unchanged parameters is saved at once, as the desktop keeps it.
  Tested on the host with a year of made-up reviews (changed, applied,
  cancelled, stopped by closing).
- **Deck options grouped as the desktop's** (its sections and order, labels
  from the fork's own strings): Daily limits, New cards, Lapses (with the two
  collection-wide same-day switches), Scheduler, the chosen scheduler's
  sections, Burying, Audio, Timer, Auto advance, Advanced (FSRS's minimum
  interval with FSRS). Scheduler: the Review scheduler is the choice (picking
  one turns FSRS on; no separate on/off row; a collection on SM-2 shows
  "SM-2"), the Fallback with RWKV-Instant (RWKV-Curve recommended), Desired
  retention "Preset" / "This deck"; `src/scheduler_choice.rs` ports
  `scheduler-choice.ts` with its tests. RWKV section with RWKV is chosen
  (Instant and Curve parts, Advanced: model Small/Tiny and "one model", kept
  per console like the desktop's per-profile settings, then RWKV-Instant's
  queue updates). FSRS section only when FSRS is the scheduler or the
  Fallback: parameters, Optimize, FSRS-7's options, Dynamic DR (ADR) with its
  clamp, Optimize and Evaluation search filters, Reschedule cards on change
  (per screen, as the desktop's), health check. Dynamic DR is
  refused without a calibration (Anki can't schedule its cards then: the
  desktop only warns); turning it on offers the optimization that calibrates
  it and turns it on when saved.
- **Not ported** (desktop-only extras of the fork's page): "Optimize all
  presets", the custom decay table, "Same-day reviews: Help me decide",
  editing ADR's policy/calibration arrays by hand and its DR plot, the
  workload simulator. Card info `extra_rows` (filled by the desktop's Python).
- **Next**: on-console check with a collection from the desktop fork (also:
  how long Optimize takes on the console's CPU, and its memory), then
  phase 3.
