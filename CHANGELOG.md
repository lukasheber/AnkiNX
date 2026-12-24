# Changelog

AnkiNX follows [semantic versioning](https://semver.org/) (0.x while
features are still arriving). The version lives in `VERSION`: the `.nro`
(hbmenu shows it) and `switch/anki_switch_core/Cargo.toml` must match, and
`switch/build_core.sh` checks this.

How to release: update `VERSION` and the crate version, add a section here,
build, then commit and tag (`git tag v0.2.0`).

## 0.13.12-fsrs7 (2026-12-24, experimental)

A round of fixes for problems found by testing AnkiNX harder: broken cards,
interrupted saves and syncing between two devices. RWKV also starts as soon as
a deck uses it.

### RWKV

- **RWKV starts as soon as a deck uses it.** After choosing an RWKV scheduler
  in Deck options, or syncing a preset that uses one, FSRS kept scheduling the
  deck until AnkiNX was opened again. The same happened when RWKV-Curve was
  added to a deck that used only RWKV-Instant.
- The notice that RWKV can't run on this console no longer comes back after
  every sync.

### Studying

- **No more crash on some malformed formulas.** A formula such as `x^\over`
  closed the app each time its card came up. It is now shown as text.
- **Room for nested formulas.** A formula with many fractions or roots inside
  each other could need more memory than its thread had, and close the app.
- **Photos the right way up.** Pictures taken with a phone could appear
  sideways. They are now turned as in Anki.
- **Large photos.** They take much less graphics memory, and a card with very
  many of them shows the later ones less sharp instead of using all of it.
- **No more waiting for a template's logo.** Some note types, such as AnKing's,
  bring a very large picture that was read again on every answer. It is now
  read much faster, and only once.
- **Scrolling a card by touch goes the right way.** Dragging a finger moved
  long cards backwards. They now follow the finger. A also answers right after
  a touch: the first press used to be ignored.
- **Formulas on the line.** Formulas in the middle of a sentence sat a little
  too high. They now stand on the text's line, and so do formula pictures
  copied from Wikipedia.
- **Many more formulas are drawn.** Dozens of common commands, such as
  `\partial`, `\cap`, `\hbar`, `\mbox` and `\left\langle`, left a formula as
  raw LaTeX. They now work, and so do colours, tables with lines, arrows with
  text and commands of your own (`\def`). Matrices inside a sentence are no
  longer tiny.
- **Better chemistry.** `\ce` now reads isotopes, bonds, radicals, conditions
  below an arrow and symbols such as `\Delta`, and sets `e-` and `pH` upright.
- **Formulas in the text's colour.** Formulas and icons drawn by a template
  take the colour of the words around them, and older `[latex]` pictures can
  be read in night mode.
- **A template's own night mode counts.** Colours a note type sets for night
  mode were overruled by AnkiNX's, and white text on a coloured label could
  turn dark.
- **Template scripts are left alone.** AnkiNX looked for formulas in a
  template's own code too, which broke many that work with brackets, such as
  those that add furigana. Only the text of a card is searched now, as in Anki.
- **Lists as written.** Lists lettered a, b, c or with Roman numerals, and
  items given their own number, were all counted 1, 2, 3.
- **Repeated background pictures** are tiled instead of smeared, and text set
  in capitals includes accented and Cyrillic letters.
- **No more crash on the whiteboard.** Going to the next card with a button
  while still drawing closed the app.
- **Emoji.** Most were boxes, in cards and in deck names. AnkiNX now draws them,
  in the colour of the text.
- **Deck names in every script.** Names in Thai, Hindi or Vietnamese were boxes
  in the menus, Arabic and Hebrew ones too, and Japanese ones had the Chinese
  forms of their characters.
- **Pictures that arrive while you study.** A picture still being downloaded
  stayed missing until you left the deck.
- **More card buttons work.** Buttons written with `onClick` (with a capital
  C), or with the handler on a new line, did nothing.
- **Leeches are announced every time.** A leech that lapsed enough to be
  suspended again disappeared without a word. AnkiNX now says so each time,
  as Anki does.
- **Auto advance waits for you.** With the card menu, the keyboard or a card's
  information open, the cards kept changing behind it, so "Suspend card"
  could reach another card and a typed answer could be lost. The time now
  starts again when you are back on the card.
- **A mistyped due date no longer ends the session.** AnkiNX says what is
  wrong and the card stays, to try again.

### How cards look

AnkiNX was compared with a browser on the templates of popular shared decks
(AnKing, Lapis, Senren, JP Mining Note, Kaishi, Prettify and others). Most of
them now look the same in both.

- **Modern templates.** Nested rules, layers, variables, `:has()`, container
  queries, sizes such as `min()` and `fit-content`, newer ways to write a
  colour, and text or numbers that a style adds (`::before`, counters) all
  work now.
- **Things are where they belong.** Centred boxes, columns, grids, floats,
  margins and hidden parts are placed as in Anki. Buttons and boxes centred in
  the height of the card no longer stick to the top.
- **Lines end where they should.** Long words and web addresses no longer run
  off the card. Japanese and Chinese lines don't begin with a full stop, and a
  comma stays with its word.
- **Tables as in Anki.** Columns, cells that span several others, captions,
  cell padding and borders have the sizes and colours they have in Anki.
- **Bullets and numbers follow the text.** In a centred list they stand beside
  the words, and a template can change their colour or use its own signs.
- **Foldable sections** (`<details>`) start closed, with the small triangle,
  and a tap opens them.
- **Sharper boxes.** Thin borders are one crisp line, and boxes of one colour
  no longer show a hairline between them.
- **Rounded corners cut what is inside**, text can have shadows, and dotted,
  dashed, wavy and double underlines look the part.
- **Image occlusion note types that draw their own masks**, such as AnKing's
  "one by one", show them.
- **Complex layouts open at once.** Boxes inside boxes several levels deep
  could take seconds, or minutes, and text could go missing in some of them.
- **No more crash on badly broken HTML,** such as thousands of unclosed tags.

### Scripts in cards

- **Large templates open much faster,** and they get the time and memory they
  need: note types that bring a whole Markdown editor used to stop halfway.
- **The page behaves as in Anki.** HTML with mistakes is repaired the same
  way, and more than two hundred small behaviours that templates rely on were
  checked against Chrome and corrected, from lists that update themselves to
  text ranges, tables and forms.
- **Dates, numbers and sorting by language** (`toLocaleDateString`, `Intl`,
  `localeCompare`) work.

### Syncing and your data

- **The right streak after a sync.** Reviews from other devices left the
  streak on the deck list out of date until the next day.
- **Settings survive a power cut.** Settings, your login, the profile list
  and Memory Forest's memory are saved so that a crash or an empty battery
  at that moment can't erase them.
- **Interrupted downloads are finished.** If the console turned off just as a
  downloaded or restored collection was taking the old one's place, the next
  start opened an empty collection. It now completes the change.
- **Half-written backups are cleaned up.**

### Smaller fixes

- Pressing B at the very moment a finger left a menu could leave AnkiNX
  deaf to every button until it was restarted.
- A card's information or the custom study menu no longer opens over the
  screen you have moved on to meanwhile.
- A finished update is no longer announced twice.
- A value that makes no sense in `settings.json` no longer keeps AnkiNX from
  opening.
- In the light theme, the deck list was hard to read for the seconds a large
  forest takes to appear.
- Opening another card from the browser right after leaving one no longer
  moves the focus away.
- The statistics' heatmap was a day ahead between midnight and the hour your
  day starts at in Anki.
- A card with a running timer could come back over the "finished" screen.
- The browser's preview runs a card's scripts, so note types that build the
  card with them (such as Markdown ones) are no longer blank there. Hint fields
  open, and image occlusion cards show their masks.
- With one Joy-Con, changing a button could leave two answers on the same one.
- Long values in a row are cut with "..." (and scroll while highlighted) instead
  of running into the name beside them, as deck names did in the browser.
- Settings without a value beside them cut long names in the middle of the row
  (seen in Spanish, Portuguese and Japanese).
- Statistics showed two boxes in the middle of "Studied 12 cards in 3 minutes
  today", and some of Anki's longer messages broke their lines too early.
- Card templates with their own play button: a second press plays the sound
  again once it has ended (it took two), and what a template does at the end
  of a sound now happens.
- Card buttons whose code reads `event` without being given it did nothing.
- A chemical formula written without braces (`\ce H`) no longer keeps the
  others in the same expression from being drawn.
- Drawings made by a card's own code (canvas): full circles drawn the other way
  round were missing, pictures made much smaller came out in the wrong size,
  and colour gradients on text were shifted.

## 0.13.11-fsrs7 (2026-12-22, experimental)

Deck options, redone for the controller: everything in sections, help on X,
and no typing for numbers and steps. It also fixes a crash when closing AnkiNX
while RWKV gets ready.

### Deck options

- **Sections.** The options are grouped on the left, as in Settings, so there
  is no long list to scroll through. The scheduler comes first, with the
  settings that depend on it right below.
- **Help on X.** Press **X** on an option to read what it does, in Anki's own
  words, and in your language where Anki has a translation.
- **Numbers without the keyboard.** Left and right change a number, up and
  down change it faster, and it stays within the allowed range. **Y** types
  it. Custom study has this too.
- **Learning steps without the keyboard.** Choose a step with left and right,
  change it with up and down, and add or remove steps with **+** and **X**.
- **Daily limits for one deck or for today.** Set new cards and maximum
  reviews for the preset, for this deck, or for today only, as in Anki. "New
  cards ignore review limit" and "Limits start from top" are here too.
- **RWKV-Instant's limits.** The minimum of reviews can be set the same way.
  "Same-day reviews ignore review limit" is new too.
- **More RWKV options.** The prediction model and the queue updates have a
  page of their own.
- **Which decks a change affects.** Several decks can share a preset. The top
  of the screen now says how many decks a change affects. The first time you
  change a shared preset, AnkiNX asks whether to change all its decks or only
  this one, which then gets its own copy.
- **Easy Days at a glance.** The seven days are side by side.

### Easier to read

- **Clearer names.** "Don't play audio automatically" is now "Play audio
  automatically" (your choice is kept), and card scripts are called
  "Interactive cards".
- **Profiles.** Each profile's account is next to its name.
- **Values that are off** are easier to see in the dark theme.

### Fixes

- **Closing AnkiNX while RWKV gets ready** could end with "The software was
  closed because an error occurred". It now closes normally.
- **Old "Today only" limits stay off.** Changing a deck option could bring
  back a limit set for an earlier day, for example in Anki desktop.
- **One press, one row.** In long lists, a single press could skip a row
  partly hidden at the edge of the screen.

## 0.13.10-fsrs7 (2026-12-21, experimental)

Fixes for small decks and desired retention with RWKV-Instant.

### RWKV

- **Small decks no longer get stuck.** With RWKV-Instant, a deck with only
  a few review cards could stay blocked for good, waiting for other reviews
  between repeats. That minimum now starts over each study day, as in the
  FSRS-7 version for computers from its next release on.
- **Desired retention applies right away.** RWKV-Instant kept using the
  old value until AnkiNX was reopened.
- **Easier to read.** The lines of the message shown while RWKV gets
  ready no longer touch.

## 0.13.9-fsrs7 (2026-12-21, experimental)

The FSRS-7 edition catches up with the computer's FSRS-7 build 127, and
the forest gets new scenery.

### RWKV

- **Follows FSRS-7 build 127.** The models are the same, so nothing has to
  be rebuilt after the update.
- **Custom Study keeps your progress.** With RWKV-Instant, raising
  today's review limit no longer changes how far you are towards the
  minimum of reviews per day.
- **Counts that agree.** The screen at the end of a deck and the deck
  list agree on whether reviews are left.
- **Less battery after changing the model.** The console goes back to
  its normal speed as soon as RWKV is ready, even if you stay in the
  deck options.

### Forest

- **New scenery: Chalkboard.** The forest in coloured chalk on a green
  blackboard, by a sandy bay, from Memory Forest 1.9. Pick it in
  **Settings › Background**.
- **Frozen river market stays until December 31**, instead of the 25th.
- **Heatmap tiles that match the scenery.** The study heatmap has each
  scenery's own tiles: brushstrokes in Starry night, ice in
  Frozen river market, chalk in Chalkboard and more. They were plain
  squares.

## 0.12.11 (2026-12-21)

New scenery for the forest, and study heatmaps that match it.

### Forest

- **New scenery: Chalkboard.** The forest in coloured chalk on a green
  blackboard, by a sandy bay, from Memory Forest 1.9. Pick it in
  **Settings › Background**.
- **Frozen river market stays until December 31**, instead of the 25th.
- **Heatmap tiles that match the scenery.** The study heatmap has each
  scenery's own tiles: brushstrokes in Starry night, ice in
  Frozen river market, chalk in Chalkboard and more. They were plain
  squares.

## 0.12.10 (2026-12-13)

AnkiNX now runs on Anki 26.11.

### Anki 26.11

- **Lower memory in full syncs.** Uploading or downloading the whole
  collection needs less memory, which helps with large collections.
- **Typed answers ignoring case.** Cards with `{{type:ci:Field}}`
  compare your answer without regard to upper and lower case, as in
  Anki.
- **Numeric field searches.** The browser understands Anki 26.11's
  searches that compare a field's number, such as `Frequency<500`.
- **Filtered decks.** Rebuilding a filtered deck works again when FSRS
  is off.

## 0.13.8-fsrs7 (2026-12-13, experimental)

The FSRS-7 edition now keeps itself up to date, with only FSRS-7
releases.

### Updates

- **Automatic updates.** When a new FSRS-7 release is out, AnkiNX
  downloads it in the background and installs it when you exit the
  app. It never switches you to the regular build. A message says when
  it is ready, and **Settings › About › Updates** shows the progress.
  It is on by default; turn off **Download and install updates
  automatically** to be asked first, as before.
- **Studying comes first.** The download pauses while you study, while
  RWKV loads or rebuilds its model and while the FSRS optimizer runs,
  and carries on afterwards. If the connection drops or you close
  AnkiNX, it continues where it stopped next time. A file that doesn't
  match the release exactly is never installed.

### Deck options

- **Faster optimizing.** **Optimize parameters** now runs with the
  console's full CPU speed.
- **Readable notes.** The notes under options, such as the Fallback's
  description and the RWKV model note, are no longer partly covered by
  the highlight of the row above them.

## 0.12.9 (2026-12-13)

AnkiNX now keeps itself up to date, and deck options get an FSRS
section that can optimize your parameters on the console.

### Updates

- **Automatic updates.** When a new version is out, AnkiNX downloads it
  in the background and installs it when you exit the app. A message
  says when it is ready, and **Settings › About › Updates** shows the
  progress. It is on by default; turn off **Download and install
  updates automatically** to be asked first, as before.
- **Studying comes first.** The download pauses while you study and
  while the FSRS optimizer runs, and carries on afterwards. If the
  connection drops or you close AnkiNX, it continues where it stopped
  next time. A file that doesn't match the release exactly is never
  installed.

### Deck options

- **An FSRS section, as in Anki.** FSRS, desired retention, the
  preset's parameters (default or optimized), the optimizer's search,
  rescheduling on change and the health check now sit together in their
  own section.
- **Optimize on the console.** **Optimize parameters** fits FSRS to
  your own reviews, with progress and Cancel. When it finds better
  parameters, it shows how well the current and the optimized ones
  predict your reviews, and you choose which to keep.
- **Readable notes.** The notes under options are no longer partly
  covered by the highlight of the row above them.
## 0.13.7-fsrs7 (2026-12-12, experimental)

0.12.8's filtered deck actions and quieter sync icon, in the FSRS-7
edition.

The changes are those of 0.12.8, below.

## 0.12.8 (2026-12-12)

Filtered decks get their own actions, and the sync icon only reports
real changes.

### Filtered decks

- **Rebuild, Empty and Delete.** A filtered deck, such as the Custom
  Study Session, shows **Rebuild** (X), **Empty** (Y) and **Delete
  deck** (−) on its overview instead of Custom study and Options.
  Empty and Delete return its cards to their own decks, and a message
  says how many went back. Its description explains what a filtered
  deck is, as in Anki.

### Sync

- **No pending changes right after a sync.** Memory Forest's daily
  record and collapsing or expanding a deck no longer make the sync icon
  show changes to send. Both still sync with your next reviews.
- **Media count only when files move.** The file count next to the sync
  icon now appears only when media is being uploaded or downloaded, not
  while AnkiNX just checks that everything is up to date.

### Fixed

- **Readable notes in Settings.** The explanations under the options are
  easy to read in the dark theme.
- **No Draw flash.** The Draw button no longer flashes while the study
  screen opens.
- **No highlight over the sync dialog.** The deck list's highlighted row
  no longer shows through the sync dialog after studying.
- **The "···" button stays visible** on deck rows over a bright sky.
- **Steadier deck overview.** The overview no longer jumps when the
  deck's description appears, and descriptions have more space between
  lines.
- **Cleaner messages.** A message that wraps onto a second line no
  longer starts that line with a space.

## 0.13.6-fsrs7 (2026-12-11, experimental)

RWKV loads about three times faster, and AnkiNX no longer loses memory
between launches.

### RWKV

- **Loads about three times faster.** Replaying a whole review history
  (the first start, or after changing the model) now uses all three of
  the console's cores and runs the CPU at a higher speed while it works,
  as games do on loading screens. A collection with 76,000 reviews is
  ready in about 45 seconds instead of two and a half minutes.
- **Faster after each answer.** Re-scoring the queue after an answer
  gets the same boost.
- **Memory Forest waits for it.** The forest's animation pauses while
  RWKV replays the history, so the replay has the cores to itself, and
  starts again when RWKV is ready.

### Fixed

- **Full memory at every launch.** Each time AnkiNX closed, the next app
  opened from the Homebrew Menu had about 150 MB less memory, until RWKV
  no longer had enough to start. Reopening the menu is no longer needed.
- **Memory Forest stays smooth.** After RWKV replayed a whole history,
  the forest's animation needed more than twice the processing time
  until AnkiNX was closed.
- **The higher CPU speed always ends.** If an RWKV rebuild failed, or you
  left the study screen while it ran, the CPU could stay at its higher
  speed for the rest of the session, using more battery and slowing the
  graphics.

## 0.13.5-fsrs7 (2026-12-10, experimental)

0.12.7's cleaner study screen, real bold and italic text in cards and
readable light-theme deck list, in the FSRS-7 edition.

### RWKV

- **Counts update sooner.** Once RWKV has loaded, the deck counts change
  within half a second instead of up to two seconds later.

The other changes are those of 0.12.7, below.

## 0.12.7 (2026-12-10)

A cleaner study screen, real bold and italic text in cards, and a deck
list that is easy to read in the light theme.

### Study screen

- **More room for the card.** The deck name, the new, learning and due
  counts, the timer and the mark star now sit in the header, so the card
  starts right under it. The card has rounded corners.
- **Flags on the card.** A flagged card shows a band in the flag's colour
  along its top edge.
- **Draw is now optional.** The Draw button is off by default. To use the
  whiteboard, turn on **Settings › Study › Show the Draw button over the
  card (handheld)**. Draw then sits at the card's bottom-right corner,
  with **Clear** beside it while you draw.
- **Cards stand out in the dark theme.** The card is a shade lighter than
  the screen, so its edges are easy to see.

### Cards

- **Real bold and italic.** Bold text uses a true bold typeface for Latin
  and Japanese instead of a thickened regular one. Serif and monospace
  text have their own bold and italic styles.
- **Bold stays bold in deck fonts.** When a deck's own font lacks some
  characters, such as Japanese in a Latin-only font, those characters are
  bold too.
- **Faster first cards.** Cards that use their own fonts or bold text
  open faster the first time.

### Themes

- **A readable deck list in the light theme.** Over a Memory Forest
  background, the deck list always uses light text on a darkened scene,
  whatever the theme. Without a background, it follows the theme.
- **Theme changes apply at the next launch.** Choosing another theme in
  **Settings › About › Theme** asks you to restart AnkiNX, instead of
  leaving open screens half in the old colours.
- **Matching counts.** In the light theme, the deck overview and the
  study screen use the same count colours as the deck list.

### Fixed

- **The deck list keeps your place.** Coming back from studying, a deck's
  overview or Settings, the focus returns to the deck you were on instead
  of jumping to another one.
- **No tick in action menus.** Menus of actions, such as the card menu or
  **Custom study**, no longer mark an entry as if it were selected.
- **Off looks off.** In Settings, options set to Off show it in grey
  rather than in the colour of a chosen value.
- **Flag menu.** The card menu's **Flag** item no longer ends in an empty
  box.

## 0.13.4-fsrs7 (2026-12-10, experimental)

0.12.6's dependable start, larger heatmap and fewer sync messages, in the
FSRS-7 edition.

### Changed

- **A larger heatmap.** In **Statistics**, Memory Forest's heatmap uses
  the screen's whole width, at about twice its earlier size.
- **Fewer media messages.** "Media sync complete" shows only when files
  were downloaded, uploaded or deleted. Media sync errors are still
  reported.

### Fixed

- **The deck list is ready when the loading screen closes.** With a slow
  opening sync, the loading screen could close before the list had
  loaded, and the list then appeared on its own. The list now loads
  before the sync starts.
- **Deck overview buttons appear together.** **Custom study** and
  **Options** no longer show up after the other buttons.

## 0.12.6 (2026-12-10)

A dependable start, a larger heatmap and fewer sync messages.

### Changed

- **A larger heatmap.** In **Statistics**, Memory Forest's heatmap uses
  the screen's whole width, at about twice its earlier size.
- **Fewer media messages.** "Media sync complete" shows only when files
  were downloaded, uploaded or deleted. Media sync errors are still
  reported.

### Fixed

- **The deck list is ready when the loading screen closes.** With a slow
  opening sync, the loading screen could close before the list had
  loaded, and the list then appeared on its own. The list now loads
  before the sync starts.
- **Deck overview buttons appear together.** **Custom study** and
  **Options** no longer show up after the other buttons.

## 0.13.3-fsrs7 (2026-12-08, experimental)

0.12.5's smoother start and easier-to-read deck lists, in the FSRS-7
edition, and fixes to the offer of faster RWKV options.

### Changed

- **A smooth start.** AnkiNX shows a loading screen until the deck list,
  its counts and the forest are ready, then fades it in, instead of the
  list jumping into place. The opening sync runs behind it, and its
  messages appear once the list is up.
- **Easier-to-read counts.** Over a forest, deck names, the New, Learn and
  Due counts and the status line get a soft shadow, and the column colours
  are adjusted to stand out on every scenery.

### Fixed

- **Menus no longer show battery, Wi-Fi and clock** in their corner, for
  example when choosing the forest's scenery.
- **The offer of faster RWKV options is readable.** Its text ran off the
  screen on one line.
- **The offer also comes when every other card waits.** With **Precompute
  next card before this card answer** on, answering before RWKV is done
  makes every other card wait; two slow answers out of the last three now
  count, not only three in a row.

## 0.12.5 (2026-12-08)

A smoother start and easier-to-read deck lists.

### Changed

- **A smooth start.** AnkiNX shows a loading screen until the deck list,
  its counts and the forest are ready, then fades it in, instead of the
  list jumping into place. The opening sync runs behind it, and its
  messages appear once the list is up.
- **Easier-to-read counts.** Over a forest, deck names, the New, Learn and
  Due counts and the status line get a soft shadow, and the column colours
  are adjusted to stand out on every scenery.

### Fixed

- **Menus no longer show battery, Wi-Fi and clock** in their corner, for
  example when choosing the forest's scenery.
## 0.13.2-fsrs7 (2026-12-08, experimental)

The FSRS-7 edition catches up with the computer's FSRS-7 build 124, offers
faster RWKV options when studying is slow, and has 0.12.4's faster study
screen and forest.

### Added

- **Faster RWKV options when studying is slow.** With RWKV-Instant, if the
  next card keeps waiting 1.5 s or more for RWKV after your answers, AnkiNX
  explains why and offers to turn on **Precompute next card before this
  card answer** in the deck's preset, then, if still slow, **Use faster,
  approximate queue updates**, saying what each changes. Both are the
  computer's own options and sync with the preset. **Settings › Study** can
  turn the offer off.

### Changed

- **Follows FSRS-7 build 124.** As on the computer, **Precompute next card
  before this card answer** is off by default, and RWKV reads your review
  history faster when AnkiNX starts.
- **Cards come sooner, and the forest is faster** (from 0.12.4).

### Fixed

- **Sync keeps FSRS consistent.** When the same card was reviewed on two
  devices, sync now reconciles its FSRS memory, as on the computer.
- **Security update** of the JSON library the backend uses.

### Good to know

- The first start with RWKV after updating takes longer, a few minutes on a
  large collection: RWKV rebuilds its memory once.
- For the same choices as on the computer, update the computer's FSRS-7
  build to 124.

## 0.12.4 (2026-12-08)

A faster study screen and forest, and a security update.

### Changed

- **Cards come sooner.** After an answer, the next card no longer waits up
  to a second for a background task to start.
- **A faster forest.** The full-screen forest and the deck list's streak
  and pace open faster on big collections, and choosing a deck no longer
  regrows the forest.

### Fixed

- **A background task that fails no longer stops the others.**
- **Security update** of the JSON library the backend uses.

## 0.13.1-fsrs7 (2026-12-06, experimental)

The FSRS-7 edition gets 0.12.3's forest: Memory Forest 1.8, with the year's
recap and Customize Nature (below).

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX-fsrs7.nro`
to `/switch/` on the SD card, replacing the previous one.

## 0.12.3 (2026-12-06)

The forest catches up with Memory Forest 1.8.

### Added

- **Your year in the forest.** From December 1 to January 15, the deck list
  offers a look back at your year: your forest, the days you studied with
  the year's heatmap filling in, your best streak, month and day, the decks
  you learned to their last card, the animals that came, a word for your
  rhythm, and a summary. Open it later with **Y** on the full-screen forest.
- **Customize Nature.** **Settings › Background › Nature** now has the
  add-on's options for each level: turn the crows on leeches, tall grass
  and tumbleweeds on or off, and choose after how many days the asteroid
  strikes, a fire breaks out and goes out, or the grass grows.

### Changed

- **The forest follows Memory Forest 1.8.** A new install's first day says
  where all the trees came from, a forest's first week makes its newest
  tree easy to find, preview reviews in filtered decks no longer plant
  trees, and ponds stay rarer in a long history, as in the add-on.

### Good to know

- **Using the FSRS-7 edition (`AnkiNX-fsrs7.nro`)?** The same changes are
  in **0.13.1-fsrs7**.

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX.nro` to
`/switch/` on the SD card, replacing the previous one.

## 0.13.0-fsrs7 (2026-12-01, experimental)

The FSRS-7 edition catches up with the computer's FSRS-7 build 118 (Anki
26.11b1): new RWKV models, suspended cards as new cards, and gathering new
cards by a note field.

### Added

- **New RWKV models.** RWKV-Curve and RWKV-Instant use build 118's models,
  for both the Small and the Tiny size, the same models the computer uses.
- **Suspended cards as new cards.** **Deck options › Daily Limits ›
  Include suspended cards in the learnable pool** lets suspended cards fill
  new-card slots. Answering one unsuspends it; cards you studied before keep
  their scheduling. **Suspended card order** chooses whether they come before
  new cards, after them, or mixed in.
- **Gather new cards by a note field.** **Deck options › Display Order ›
  New card gather order** offers **Note field (ascending)** and **Note field
  (descending)**, with a choice of field (the note type's sort field by
  default).
- **New cards before the minimum reviews.** With RWKV-Instant, **Deck
  options › Daily Limits › New cards ignore minimum reviews** introduces new
  cards before reviews pulled forward only to reach **Minimum reviews per
  day**.
- **Typing answers that ignore case.** Cards using `{{type:ci:Field}}`
  accept an answer whatever its capitals, as on the computer.

### Changed

- **RWKV-Instant's daily options moved to Daily Limits.** **Minimum reviews
  per day** and **Also honor subdeck minimums** now sit with the other daily
  limits, as on the computer.
- **Finer easy days.** **Deck options › Easy Days** sets each weekday in 25%
  steps, from Minimum (0%) to Normal (100%).

### Good to know

- The first start with RWKV after updating takes longer, up to a few
  minutes on a large collection: RWKV builds its memory again for the new
  models, once.
- For the same choices as on the computer, update the computer's FSRS-7
  build to 118 too: older builds don't have the new options.

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX-fsrs7.nro`
to `/switch/` on the SD card, replacing the previous one.

## 0.12.2 (2026-12-01)

A security update: AnkiNX now builds on Anki 26.09.4.

### Changed

- **Safer syncing.** AnkiWeb sync and downloads no longer trust the
  compromised eMudhra intermediate certificates, and the certificate checks
  include the latest fixes, as in Anki 26.09.4.

### Good to know

- Anki 26.09.4's other fixes concern the computer's editor and are not
  part of AnkiNX.
- **Using the FSRS-7 edition (`AnkiNX-fsrs7.nro`)?** Keep **0.13.0-fsrs7**.

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX.nro` to
`/switch/` on the SD card, replacing the previous one.

## 0.12.1-fsrs7 (2026-11-26, experimental)

The FSRS-7 edition follows the regular 0.12.1: Simplified Chinese and a
hiragana keyboard.

### Added

- **Simplified Chinese.** **Settings › Language › 简体中文**, including the
  edition's RWKV and FSRS-7 options. Anki's own text (deck options,
  scheduling messages) follows in Simplified Chinese.
- **Hiragana keyboard.** **Settings › Study › Hiragana keyboard** chooses
  the card types whose typed answers are hiragana, for example the reading
  cards of a WaniKani-style deck. Type romaji and it becomes hiragana as you
  type (ka → か, nn → ん, kka → っか); capitals give katakana. Other card
  types in the same deck keep the normal keyboard.

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX-fsrs7.nro`
to `/switch/` on the SD card, replacing the previous one.

## 0.12.1 (2026-11-26)

AnkiNX in Simplified Chinese, and a hiragana keyboard for typed readings.

### Added

- **Simplified Chinese.** **Settings › Language › 简体中文**. Anki's own
  text (deck options, scheduling messages) follows in Simplified Chinese.
- **Hiragana keyboard.** **Settings › Study › Hiragana keyboard** chooses
  the card types whose typed answers are hiragana, for example the reading
  cards of a WaniKani-style deck. Type romaji and it becomes hiragana as you
  type (ka → か, nn → ん, kka → っか); capitals give katakana. Other card
  types in the same deck keep the normal keyboard.

### Good to know

- With the system keyboard, romaji becomes hiragana when you confirm.
- **Using the FSRS-7 edition (`AnkiNX-fsrs7.nro`)?** Install
  **0.12.1-fsrs7** instead. From 0.12.0-fsrs7 on, the app offers it by
  itself.

### How to update

In AnkiNX, open **Settings › About › Updates**, or copy `AnkiNX.nro` to
`/switch/` on your SD card.
## 0.12.0-fsrs7 (2026-11-21, experimental)

The FSRS-7 edition now updates itself, and follows the regular 0.12.0.

### Added

- **In-app updates for this edition.** **Settings › About › Updates** now
  offers new releases of the FSRS-7 edition, and never the regular build,
  which would replace it.

### Good to know

- Everything in the regular 0.12.0 was already in 0.11.1-fsrs7: switching
  presets, display order, easy days, the narrower thumb keyboard and the
  calmer loading message.
- On 0.11.0-fsrs7 or 0.11.1-fsrs7, the app offers the regular 0.12.0. Don't
  take it: install this release by hand once. Later releases arrive in the
  app.

### How to install

Copy `AnkiNX-fsrs7.nro` to `/switch/` on the SD card, replacing the previous
one, and start it from the homebrew menu.

## 0.12.0 (2026-11-21)

More of the computer's deck options on the console: switch presets, set the
display order and plan easy days.

### Added

- **Switching presets.** The **Options preset** row in **Deck options** now
  chooses the deck's preset, and **Manage presets** adds, clones, renames or
  removes one, or saves it to all subdecks.
- **Display order.** **Deck options › Display Order**: the order new cards
  are gathered and sorted in, where new cards and learning cards go among
  reviews, and the review sort order.
- **Easy days.** **Deck options › Easy Days**: fewer reviews on the days you
  choose (Minimum, Reduced or Normal for each weekday).

### Changed

- **Thumb keyboard.** Each half is one key column narrower, easier to reach
  while holding the console.
- **Loading message.** When the next card takes more than a moment (after a
  sync or a change of options), the study screen says so instead of staying
  blank.

### Good to know

- Removing a preset makes the next sync a one-way sync, as on the computer.

## 0.11.1-fsrs7 (2026-11-21, experimental)

A fix for large collections that froze the console, and more of the
computer's deck options: display order, easy days and switching presets.

### Fixed

- **Freeze when opening a collection.** Some collections that use RWKV froze
  the console while loading or when switching to their profile, with the HOME
  menu slow or frozen too. They now open in moments.

### Added

- **Display order.** **Deck options › Display Order**: the order new cards
  are gathered and sorted in, where new cards and learning cards go among
  reviews, and the review sort order.
- **Easy days.** **Deck options › Easy Days**: fewer reviews on the days you
  choose (Minimum, Reduced or Normal for each weekday), the load balancer, and
  review fuzz with a preview of the ranges it gives.
- **Switching presets.** The **Options preset** row now chooses the deck's
  preset, and **Manage presets** adds, clones, renames or removes one, or saves
  it to all subdecks.

### Changed

- **Thumb keyboard.** Each half is one key column narrower, easier to reach
  while holding the console.
- **Loading message.** "Loading the next card" appears only when the next
  card takes more than 1.6 seconds, so it no longer flashes.

### Good to know

- Removing a preset makes the next sync a one-way sync, as on the computer.
- In-app updates don't offer this build.

### How to install

Copy `AnkiNX-fsrs7.nro` to `/switch/` on the SD card, replacing the previous
one, and start it from the homebrew menu.

## 0.11.0-fsrs7 (2026-11-21, experimental)

An experimental build for people who use the FSRS-7 fork of Anki on their
computer: FSRS-7 and RWKV scheduling on the Switch, with the same results
as the fork's desktop app.

### Added

- **FSRS-7.** Decks set to FSRS-7 on the computer are scheduled with FSRS-7
  on the console too, including its same-day intervals.
- **RWKV-Instant and RWKV-Curve.** Decks set to RWKV pick their reviews and
  intervals as on the computer. The first time, RWKV reads your whole review
  history (about two and a half minutes for 75,000 reviews); until then,
  studying those decks shows **RWKV is getting ready** and starts by itself.
  Later starts are much quicker (about 15 seconds).
- **Prediction model.** Small (the default) or Tiny, in **Deck options ›
  RWKV › Advanced**. Tiny uses less memory. Changing it reads the history
  again.
- **Optimize on the console.** **Deck options › FSRS › Optimize Current
  Preset** fits the FSRS parameters to your reviews and shows how much
  better they fit before you use them.
- **More FSRS settings.** Dynamic DR, the optimizer's search filters,
  reschedule cards on change, and the health check.

### Changed

- **Deck options as on the computer.** The same sections, in the same order,
  with the computer's wording. Choose the **Review scheduler** (and, with
  RWKV-Instant, its **Fallback** for syncing); the console shows the
  settings of the scheduler you chose.
- **Loading message.** When the next card takes a moment (after a sync or a
  change of options), the study screen says so instead of staying blank.

### Good to know

- Install it as `AnkiNX-fsrs7.nro` next to the regular `AnkiNX.nro`: both
  use the same profiles and collections.
- Studying an FSRS-7 or RWKV deck in the regular AnkiNX, official Anki or
  AnkiDroid drops the extra FSRS-7 data of the cards you answer. Stick to
  this build and the fork's desktop app for those decks.
- If there isn't enough memory for RWKV, those decks are scheduled with
  FSRS, as on phones without RWKV, and a notice says so.
- In-app updates don't offer this build. A regular release from 0.12.0 on
  would replace it.

## 0.10.0 (2026-11-20)

Type your answers without letting go of the console.

### Added

- **Thumb keyboard.** An optional on-screen keyboard for type-answer cards,
  made for typing while you hold the console in both hands. Choose it in
  **Settings › Study › Keyboard for typed answers**: split in two halves
  under your thumbs, or stacked at the right or left edge for one thumb.
  The card stays visible while you type.
- **Accents and symbols.** Hold a letter for its accented forms (é, ñ, ü,
  ç…), and tap **123** for digits and punctuation.
- **Buttons work too.** B deletes, Y types a space, + confirms and −
  cancels; the D-pad and A pick keys.

The thumb keyboard is used in handheld mode. On a TV, the system keyboard
opens as before.

## 0.9.3 (2026-11-16)

Faster reviews on decks with their own fonts.

### Fixed

- **Pause before the answer on decks with their own fonts.** Decks that
  bring a font (such as a Japanese font in WaniKani decks) had it read from
  the SD card again for every card side, so showing the answer could hang
  for a moment, and memory use grew as you reviewed. Each font is now read
  once per session.

## 0.9.2 (2026-11-16)

Two fixes: media files with non-English names, and icon fonts on cards.

### Fixed

- **Media sync failed on some file names.** A media file whose name has
  characters such as Japanese ones could stop the sync with "Failed to
  write … No such file or directory": the console refused to create it.
  AnkiNX now stores these files under a plain-letter name on the SD card,
  while your cards and AnkiWeb keep the real one.
- **Icons from a deck's own font showed as a square.** Decks such as
  WaniKani draw some radicals with an icon font. AnkiNX did not load the
  font when the deck's styling listed its files in the usual way for old
  browsers, so the icon was missing. These now show as in Anki on a
  computer.

### Good to know

- On the SD card, files with such names begin with `^u^` and are not named
  as on a computer. To take this media to a computer, sync through AnkiWeb
  rather than copying the folder.

## 0.9.1 (2026-11-15)

A fix for media sync on large collections, which could stop partway and
never finish.

### Fixed

- **Media sync stuck on large collections.** With around 17,000 media files
  or more, the sync failed at the same place every time ("Failed to write …
  No such file or directory"): the media folder had reached the SD card's
  limit for files in one folder. AnkiNX now spreads media over several
  folders, so collections of any size sync. Files already on the console
  stay where they are.
- **Interrupted media sync picks up where it stopped.** Closing AnkiNX or
  losing the connection no longer throws away up to 1,000 downloaded files.
- **The console stays awake while media syncs.** It no longer goes to sleep
  in the middle of a long download.

### Good to know

- New media is stored in `collection.media.d` beside `collection.media` in
  your profile's folder. If you copy your media to a computer by hand, move
  the files from its subfolders back into `collection.media`.

## 0.9.0 (2026-11-15)

Profiles arrive, as in Anki desktop, and the review screen gives your cards
more room. Media sync now shows its progress, and cards with SVG images or
comment-heavy templates display as they do on the computer.

### Profiles

- **Several collections on one console.** **Settings › Account & sync ›
  Profile** lists your profiles: A switches, X renames, Y deletes, and you
  can add new ones. Each has its own collection, media, backups and AnkiWeb
  login. The last one used opens at start.

### Studying

- **More room for cards.** The bottom bar is gone from the review screen;
  its button hints now sit on the right of the top bar.
- **Sharper SVG images.** SVG pictures on cards are drawn at the size they
  appear, so they stay crisp at any zoom.

### Sync

- **Media sync progress.** While media downloads in the background, the
  sync icon turns and shows the files on the console and how far it has
  got. The text disappears when it's done.
- **Clearer message.** After a sync, AnkiNX now says "Collection synced",
  since media may still be on its way.

### Fixed

- **Type-in answers on some shared decks.** Decks whose templates close
  comments with `--!>` (WaniKani Ultimate, for one) no longer mark correct
  typed answers as wrong.
- **Faster cards with large media folders.** Missing images and fonts are
  looked up only once per study session, instead of on every card.

## 0.8.0 (2026-10-30)

Your custom scheduling code from Anki desktop now runs on the Switch, and
a deck's statistics can open the cards of any day on its heatmap.

### Studying

- **Custom scheduling.** The JavaScript in your deck options (set in Anki
  desktop under **Advanced › Custom scheduling**) now runs when you study,
  as it does in Anki and AnkiDroid, so your answer buttons and intervals
  follow it on the Switch too. **Deck options › Advanced** shows whether
  your collection has some, and can turn it off (this deletes the code, as
  the reset button in Anki desktop does).

### Fixed

- **See the day's cards in a deck's statistics.** On a deck's heatmap,
  the D-pad (or a tap) now picks a day, shows its date and reviews, and A
  opens that day's cards in the browser, as clicking a day in Anki desktop
  does. Elsewhere A is greyed out instead of doing nothing.
- **Undo stays in your study session.** Pressing undo repeatedly no longer
  goes back into a deck you studied earlier, which could open one of its
  cards in the middle of your current deck.

## 0.7.0 (2026-10-25)

Introducing Memory Forest: an optional pixel-art forest behind your deck
list that grows as you study. It is a port of the Memory Forest add-on for
Anki by Barak Levy.

### Memory Forest

Off by default: turn it on in **Settings › Background**.

- **A tree for each day you learn new cards.** Trees grow as you remember
  their cards. Ponds mark the days you were away, and animals arrive as you
  reach milestones.
- **Explore the forest.** Tap the tree count next to your streak, or press
  **L**, to see it full screen. Select a tree to see its day and how well
  you remember its cards, then press **A** to open them.
- **Sceneries.** Choose one of seven, or let AnkiNX pick a new one each
  day. Halloween and Christmas sceneries appear in their week.
- **Live weather.** Optionally show the current weather and time of day in
  your city.
- **Nature.** Choose what missed days do to your forest: nothing
  (Peaceful), smoke and fire (Wild) or an asteroid strike (Merciless).
- **What counts.** Leave decks out of the forest, or start it from a chosen
  date.

### Statistics

- Tap your streak to open the statistics for all your decks, starting with
  a study heatmap. Select a day to see what you studied, then press **A** to
  open those cards.

## 0.6.0 (2026-10-24)

More cards look as they do in Anki: grid layouts, canvas drawings and text
fields in templates work, and Hindi, Thai, Arabic, Persian, Urdu and Hebrew
are shaped as in print. Also new: answering with a tap, a theme setting and
syncing after the console wakes. Verified on hardware.

Cards:

- CSS grid: cards laid out with `display: grid` show their columns
  (fixed, `fr`, `repeat()` including auto-fill/auto-fit, `minmax()`), with
  spans, gaps and alignment. They showed as one column.
- Canvas: templates that draw on a `<canvas>` (shapes, lines, curves,
  gradients, text, images) show their drawing.
- Text fields in templates show their placeholder (in grey), and tapping
  one (or highlighting it and pressing A) opens the keyboard; the text goes
  into the field, and the template sees it as typed, followed by Enter.

Languages:

- Hindi and Thai as in print: letters join into conjuncts (स्त), vowel
  signs go where they belong (the ि of हिंदी before ह) and Thai marks stack
  over their letters.
- Arabic, Persian, Urdu and Hebrew: letters join as the font intends
  (ligatures included), and harakat and Hebrew vowel points sit where they
  belong.
- Both shaped with HarfBuzz, using the Noto fonts for these scripts.

Studying:

- Tap the answer (Settings › Study, off by default): in handheld mode, a tap
  on the left third of the answer is Again and on the right third Good, or
  the card is four columns from Again to Easy.
- Theme (Settings › About): the console's, or always light or dark.
- Waking the console with AnkiNX open: the card you were studying stays,
  and the deck list refreshes its counts and syncs (automatic sync on) once
  Wi-Fi is back, or as soon as you return to it.

Fixed:

- Coming back from studying or Settings while a sync starts, the deck list's
  highlight no longer draws over the "Syncing…" dialog.

Also a new README, with current screenshots.

## 0.5.0 (2026-10-24)

Card templates' JavaScript now runs as in a browser, cards look closer to
Anki desktop, and two crashes are fixed. Verified on hardware, with a new
test deck (`test-deck/`) that has a card for each feature saying what to
check.

- JavaScript in cards: templates get a real browser page (a standard DOM
  with events, the real jQuery 3.7.1, Anki desktop's reviewer functions),
  instead of the partial DOM written for AnkiNX. Shared templates such as
  multiple-choice note types work as on the desktop. Card pages are prepared
  while you read the answer, so the next card opens quickly.
- Touch: taps that land just beside a link, button or option still reach
  it, and words inside a sentence can be tapped (for templates that react to
  them). Checkboxes, radio buttons, text fields and buttons in templates are
  drawn as such.
- Card display:
  - animated GIFs play;
  - Thai and Hindi (Devanagari) text shows, with bundled fonts;
  - chemistry formulas (`\ce{...}`, `\pu{...}`, as in Anki's MathJax);
  - subscript and superscript, `<small>`, `<mark>`, monospace text for code
    and serif text where a card asks for them;
  - box shadows, rotated, scaled and skewed elements, and badges placed on a
    word.
- Night mode: text left in night mode's light colour on a light background
  the card paints itself (a highlight, a code block) is drawn dark, so it
  stays readable. Anki and AnkiDroid show it light on light.
- Fixed: a crash after the console had been asleep with AnkiNX open.
- Fixed: a crash on opening when a dialog appeared during start-up.
- The app writes a log to `/switch/ankinx/ankinx.log` (the previous run's
  is `ankinx.old.log`), to send with a problem report.
- Update dialogs: the download question no longer shows the release notes
  (they ran off the screen as one line), and "please wait" dialogs (the
  download's progress, syncing, backing up) take the focus, so the
  highlighted row underneath no longer draws over them.

## 0.4.0 (2026-10-19)

Study streak and time estimate, backups you can restore on the console,
in-app updates, larger card text on a TV, and a clearer whiteboard.
Verified on hardware; updating from inside the app is first exercised by
updating to this release from 0.3.0 builds that have the update check.

- Deck list: the header shows about how long today's cards will take
  ("19 cards due · about 12 min", from your pace over the last 30 days),
  and the status line a study streak on the right (days in a row with
  reviews; today counts once you have studied).
- Settings > Collection: Check Database (Anki's), Back up now, and Restore
  from backup (a list of the backups by date; the current collection is
  backed up first and the next sync asks which side to keep, as in Anki).
  Backups made in the same second no longer overwrite each other.
- Updates: the app checks GitHub for a newer release when it opens (this
  can be turned off in Settings > About) and says so; Settings > About >
  Updates downloads the new .nro with progress, and it replaces the old one
  when AnkiNX exits.
- On a TV (docked), card text is a size larger by default (Settings >
  Study > On a TV: same, 125%, 150%), on top of each deck's zoom; it
  follows docking and undocking while studying.
- Whiteboard easier to recognise: the pen and bin icons (which read as
  "edit card" and "delete card") are now labelled pills, "Draw" with a brush
  and "Clear"; Draw fills blue and the card gets a blue outline while
  drawing, and the first time a hint says that you can draw anywhere on the
  card (scrolling is paused meanwhile).
- Replay on the answer side plays the question's audio first, then the
  answer's, as Anki does, unless the deck has "Skip question when replaying
  answer" (that option was editable but not applied).

## 0.3.0 (2026-10-18)

Deck overview and options, custom study, statistics, a card browser, maths,
card scripts, right-to-left text, translations and a reworked main screen.
Verified on hardware.

- Deck list: the table is only as wide as the deck names need, centred, so
  the counts sit close to the names; the header shows "N cards due" under
  AnkiNX; Y reads Expand or Collapse for the highlighted deck and is greyed
  out on decks without subdecks; A reads Study.
- Deck list header: Sync (X), Settings (−) and Exit (+) on the right, as
  button glyph and icon, tappable; a dot on Sync while changes are not on
  AnkiWeb. The footer keeps what applies to the highlighted deck.
- Deck list status line, fixed under the list (it doesn't scroll away):
  "Studied N cards in X minutes today (Ys/card)" for the whole collection,
  as under Anki's deck list ("No cards studied today yet" before the first
  review), and the AnkiWeb account on the left (cloud icon and username,
  cut with "…" before it reaches the study line).
  The header reads "No cards due" when nothing is due.
- Deck overview redesigned: today's counts and the totals in a panel with
  Study now (which holds the focus), the other actions as outlined buttons
  below, then the description; the group is centred on the screen. Works
  in the dark theme too (the "cards due" line was hard to read there).
- Slimmer top bar on every screen (72 px instead of 88).
- Finished screen: "Studied N cards in X minutes today (Ys/card)" under the
  congratulations, as in Anki.

- Maths in cards (`\(...\)` inline, `\[...\]` display, as Anki's MathJax):
  typeset natively with Typst (LaTeX converted by MiTeX), drawn as SVG on the
  text baseline, cached on the SD card. The `.nro` grows to about 76 MB.
- Footer shows "Toggle masks" for X on Image Occlusion answers.
- Controls: one Joy-Con held sideways is detected and grades with SL / Y / A /
  SR; every reviewer button can be rebound per layout.
- Settings screen on − (Account & sync, Controls, Study, About), replacing the
  account dialog.
- JavaScript in card templates (QuickJS-ng with a small DOM): scripts run on
  load, onclick and listeners on tap, timers, state kept from question to
  answer as in Anki. Can be turned off in Settings > Study.
- Card scripts written for jQuery work without it (a built-in subset of
  jQuery), as do `pycmd("ans")` / `pycmd("ease3")`, checkbox and radio taps,
  `<label>` taps and more selectors (`:nth-of-type`, `:checked`, ...).
  Tested with a shared multiple-choice note type.
- Deck overview: R on a deck (or tap ⋯ at the end of its row) shows
  today's counts and the deck's description, with Study now (A), Custom
  study (X) and Options (Y).
- Deck options: limits, learning steps, intervals, lapses and leeches,
  burying, audio, FSRS and desired retention (or SM-2's ease and
  multipliers), saved to the deck's preset at once; a shared preset says so.
  "Don't play audio automatically" is honoured while studying.
- Custom study: raise today's limits, review forgotten cards, review ahead,
  preview new cards, or study by card state and tag; the session starts at
  once.
- Answer timer (deck option) in the reviewer's header, and auto advance as
  in Anki 23.12+: started from the card menu, it shows the answer and then
  answers (or buries, or reminds) after the deck's seconds, waiting for the
  audio if the deck says so. Both are set in deck options.
- Statistics: today's study, a 30-day forecast, a 26-week review heatmap,
  true retention and card counts, for a deck (R on its overview) or the
  whole collection (Settings > Statistics).
- Fix: crash when going back from a card preview to the browser (the list
  was rebuilt, deleting the row that still had focus). The same pattern is
  removed from deck options (FSRS switch) and Settings > Controls (button
  capture and reset): rows are now updated in place.
- Translations: Portuguese (Brazil), Spanish and Japanese, following the
  console's language or Settings > About > Language.
- Read-only card browser (L on the deck overview): any Anki search, the
  matching cards with deck, flag and suspension, a preview, and flag /
  suspend / unsuspend from it.
- Self-hosted sync server: Settings > Account > Sync server.
- Whiteboard (handheld): the pen in the reviewer's header lets you draw over
  the card; the bin clears it, and each new card starts clean.
- Settings > Study: swipe to answer (← Again, ↓ Hard, → Good, ↑ Easy) and
  rumble when answering, both off by default.
- Card zoom (stick presses) is remembered per deck; Redo in the card menu.
- Dropdown menus show only their button hints too (no clock).
- + quits only from the deck list (it syncs first when automatic sync is
  on); the reviewer and settings have no + (B goes back).
- Footer: only button hints, centred (no battery, Wi-Fi or clock); X shows
  only on cards with hints (or masks to toggle); A only shows the answer
  and has no hint (the Show Answer button shows it); Y reads "Hold: card
  options" on sides without audio.
- Replay buttons work in templates with broken HTML (an unclosed `<div`
  that swallows the field's play link), as they do in Anki; and a replay
  started as another sound ended is no longer silenced.
- Image Occlusion: X toggles the masks on "hide one, guess one" answers too
  (Anki's back template always has the toggle).
- Card menu: hold the replay audio button (Y; the stick press on one
  Joy-Con) or tap ⋯ in the header to flag the card, mark the note, bury,
  suspend, forget, set the due date, or see the card's (or the previous
  card's) info and review history. The header shows the flag and ★ mark.
- Messages as in Anki: a leech dialog after answering; on the finished
  screen, when the next learning card is due (studying resumes then), and
  whether daily limits held cards back or some were buried.
- Card buttons without touch: the D-pad (Left/Right, then Up/Down) highlights
  what a tap could activate (template buttons and options, links such as
  audio replay, form controls); A taps it, B removes the highlight. With
  nothing highlighted, A and Up/Down work as before.
- Card fonts from the media folder (`@font-face` in the note type's CSS, as
  shared decks use for Japanese, Arabic or Persian fonts): TrueType and
  OpenType, with their bold and italic faces; missing glyphs come from the
  system font.
- Right-to-left text: Persian and Arabic letters are joined as they should
  be (they showed as separate letters, or not at all: the Switch's fonts
  have no Arabic, so DejaVu Sans is bundled as a fallback), and words and
  lines read right to left, also with `dir="rtl"`. Hebrew is reordered too.
- Furigana (`{{furigana:...}}` and `<ruby>` in cards) shows the reading
  above the text, as in Anki, instead of after it.
- Inline `<svg>` in cards, and `data:` image URIs (such as SVG icons in CSS
  backgrounds), are drawn.
- Fix: script-edited cards no longer garble characters whose UTF-8 encoding
  contains byte A0 (such as "à" or Persian letters).

## 0.2.0 (2026-10-17)

First version verified on hardware for sync and study.

- AnkiWeb login screen (email and password rows that each open the system
  keyboard), replacing two keyboards in a row, which lost the input box on
  hardware.
- Sync fixes found on hardware:
  - Full download works: collections from AnkiWeb and Anki desktop are saved
    in WAL mode, which this SQLite build rejected (error 26); the SQLite VFS
    now accepts them.
  - Horizon can't reopen a file that is open for writing: full download and
    backups no longer do that.
  - Rust thread-locals no longer run out of libnx TLS slots ("out of TLS
    keys" abort when loading a collection or syncing).
  - Clean exit: the backend shuts down before the network does (no crash
    dialog after +).
- Automatic sync when the app opens, after studying and before + exits; on
  by default, switchable in the account menu (-). Verified on hardware (open,
  after studying); exit with + only syncs when something is still unsynced.
- Type-in-the-answer cards (`{{type:...}}`): answer box with the system
  keyboard, Anki's comparison on the answer side.
- Image Occlusion cards: masks drawn natively; X toggles them on the answer
  side. Verified on hardware.
- "Missing media file" notice instead of silent audio.
- Backups (.colpkg) written after closing, restorable in Anki.
- New app icon.
- `crash.log` in the data folder records Rust panics.

## 0.1.0

First builds: deck list, review with Anki's scheduler, hints, audio, images
(PNG/JPEG/WebP/SVG), manual sync.
