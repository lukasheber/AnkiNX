# AnkiNX: interface design

How the app is laid out and why, as built. It began on 2026-10-17 as the
plan for the controls and the ROADMAP backlog; every part of that plan is
done, so this page now describes the app and keeps the decisions taken.
Feature status lives in [app/ROADMAP.md](../app/ROADMAP.md).

## Principles

- **Controller first, touch everywhere.** Every action has a button, and
  every button action can also be tapped. Footer hints show the current
  buttons and follow the key bindings.
- **One screen, one job.** Few screens, built from Switch system patterns:
  side tabs (as System Settings), bottom-sheet lists (borealis dropdowns),
  dialogs.
- **The fast path stays fast.** A on a deck starts studying at once; the
  rest is one button away, never in the way.
- **Same layout handheld and docked.** Sizes scale with the resolution (720p
  handheld, 1080p docked); card text is larger on a TV (Settings › Study).
- **Touch controls within thumb reach.** Handheld touch controls sit near
  the screen's edges, where thumbs are while holding the console (the
  keyboard is narrow for the same reason).
- **Follow Anki.** Anki desktop and AnkiDroid decide names, options and
  behaviour; deck options are grouped as on the desktop's page. AnkiNX adds
  only what the console needs.
- **Nothing over the opening screen.** The app opens on a loading screen
  until the deck list, its counts and the forest are ready (10 s at most).
  The opening sync runs behind it and says so there; dialogs and
  notifications wait until it is gone (`app::holdUi`, `app::whenShown`,
  `app::notify`).
- **Automatic work doesn't stop the user.** Automatic syncs report problems
  as notifications; only actions the user started open error dialogs.

## Controls

| Action | Pro Controller / two Joy-Cons | One Joy-Con, sideways |
| --- | --- | --- |
| Show answer | A | A |
| Again / Hard / Good / Easy | ZL / L / R / ZR | SL / Y / A / SR |
| Good (shortcut) | A on the answer side | A (Good's own button) |
| Undo | − | X on the answer side |
| Replay audio (hold: card menu) | Y | Stick press |
| Show hints / toggle masks | X | X on the question side |
| Zoom − / + | Left / right stick press | not mapped |
| Back to decks | B | B |

A single sideways Joy-Con is detected (only single Joy-Cons connected) and
its layout used automatically. **Settings › Controls** rebinds each action
per layout (Automatic, Standard, One Joy-Con): choose an action, press the
new button; a button already taken swaps with it.

Elsewhere:

| Screen | Buttons |
| --- | --- |
| Deck list | A study · R deck overview · Y expand/collapse · X sync · L forest (when on) · − Settings · + exit |
| Deck overview | A study now · X custom study · Y options · L browse · R statistics · B back |
| Full-screen forest | A the day's cards in the browser · Y the year's recap · B back |

The deck list's header has the same actions as touch buttons (sync, forest,
settings, exit). + exits only from the deck list, never while studying or in
Settings.

Cards without touch: D-pad Left/Right highlights what a tap could activate
(template buttons and options, links, form controls), Up/Down move the
highlight, A taps it, B removes it. Without a highlight, A and Up/Down keep
their usual jobs; Left/Right bound to a reviewer action take precedence.

## Screens

### Deck list

Decks with New, Learn and Due counts, the time they should take ("about N
min"), the study streak and the sync state on the status line. With Memory
Forest on (Settings › Background), the forest grows behind the list and its
tree count opens it full screen. Counts over a forest have a soft shadow so
they read on every scenery.

### Studying

```
┌ Japanese::Kanji                          ⊖ Undo  Ⓨ Hold: card options  Ⓑ Back ┐
│ 3  0  12  0:12  ★                                                            │
│                                     学                                      │
│                              ─────────────────                              │
│                               learn, study                                  │
│                                                                             │
├─────────────────────────────────────────────────────────────────────────────┤
│        [ZL Again <1m]  [L Hard <6m]  [R Good 1d]  [ZR Easy 4d]        ✎     │
└─────────────────────────────────────────────────────────────────────────────┘
```

- Header: on a second line under the deck name (a long one ends in "..."),
  as on the deck list, so they never move: the counts, the
  answer timer when the deck's options show it, and ★ when marked. A flag is a
  band of its colour along the card's top edge. The whiteboard (handheld) is
  a quiet grey brush icon at the bottom-right corner, beside the buttons and
  off the card's text, where the right thumb is; tinted blue while drawing,
  with Clear as an icon at the bottom-left.
- **Card menu** (hold Y): a bottom-sheet list: flag (seven
  colours), mark, bury card/note, suspend card/note, forget, set due date
  (`0` = today, `3-7` = a random range, as in Anki), card info, previous
  card info, redo, auto advance. Every action can be undone.
- **Card info**: Anki's card stats as a page of tables; B closes.
- **Messages**: leech dialog after answering; the finished screen says when
  the next learning card is due (and resumes then) and why cards stopped
  (limits, burying).
- **Touch** (Settings › Study, off by default): swipes (← Again, ↓ Hard,
  → Good, ↑ Easy; vertical ones only on cards that don't scroll) and taps on
  the answer (thirds or four columns). A tap on the question shows the
  answer.
- **Whiteboard**: the pen draws over the card instead of scrolling; the bin
  clears it; the next card clears it too.
- **Typing answers**: the thumb keyboard at the bottom (romaji to hiragana
  for the card types chosen in Settings › Study › Hiragana keyboard), or
  the system keyboard.

### Deck overview

R on a deck (or ⋯ on its row): counts, the deck's description rendered like
a card, and the actions above. **Deck options** follow the desktop page's
sections and order: presets (choose, add, clone, rename, remove, save to
subdecks), daily limits, new cards, lapses, display order, burying, audio,
timer, auto advance, easy days, advanced (FSRS on or off and its desired
retention, or SM-2's ease and multipliers). The FSRS-7 edition groups them as the
fork's desktop page, around a central Scheduler section (scheduler, its
fallback and their options), with RWKV and FSRS-7 sections and Optimize. **Custom study**
offers Anki's choices, then a number or a tag.

### Settings

Side tabs, as the Switch's System Settings:

- **Account & sync**: profile (switch, add, rename, delete), AnkiWeb login,
  automatic sync, sync server.
- **Controls**: the bindings above.
- **Study**: card scripts, answering by touch (taps, swipes), rumble, card
  text size on a TV, the typing keyboard (thumb keyboard left, right or
  split, or the system's) and the hiragana keyboard.
- **Background**: Memory Forest (scenery, what counts, nature's options,
  weather city).
- **Statistics**: all decks (Today, Forecast, Heatmap, Retention; L/R or tap
  to switch).
- **Collection**: back up now, restore a backup, Check Database.
- **About**: version and updates, language, theme, data folder, licences.

## Decisions

- 2026-10-17: deck overview on **R**, A keeps starting study directly; card
  menu on **holding Y** (a short press still replays); one Joy-Con grades
  with **SL / Y / A / SR**.
- 2026-10-18: no .apkg import from the SD card (needs a PC and a file
  browser; AnkiWeb covers it), no audio playback speed (SDL_mixer can't).
- 2026-10-24: no deck list filters (collapse all, only due decks).
- The card menu is borealis' bottom-sheet list rather than a custom
  sidebar: same items, less custom UI.
- Dropdown menus hide the battery, Wi-Fi and clock corner (0.12.5).
