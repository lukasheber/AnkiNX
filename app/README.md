# AnkiNX: the Switch app

Native homebrew app: a [borealis](https://github.com/dragonflylee/borealis)
interface (the framework behind Switchfin and wiliwili, with our patches in
`patches/borealis`) over Anki's own Rust backend (`../switch`). Card HTML and
CSS are laid out by [litehtml](https://github.com/litehtml/litehtml) (patches
in `patches/litehtml`) and drawn with NanoVG; card JavaScript runs in
QuickJS-ng on a browser page written in JavaScript (`js/`). The interface
follows AnkiDroid and Anki desktop.

Using the app (install, controls, data folder) is in the
[main README](../README.md); screens and design decisions in
[docs/ux-plan.md](../docs/ux-plan.md); feature status in
[ROADMAP.md](ROADMAP.md).

## Build

Inside WSL (toolchain: [../switch/README.md](../switch/README.md)):

```sh
bash /mnt/c/ankiswitch/tools/fetch_frontend_deps.sh   # once: borealis, litehtml, lunasvg, QuickJS, HarfBuzz, Memory Forest (app/library/PINS)
bash /mnt/c/ankiswitch/switch/build_core.sh           # Rust backend -> switch/dist
bash /mnt/c/ankiswitch/app/build.sh                   # -> app/dist/AnkiNX.nro
```

Desktop preview (same interface code, runs under WSLg; no root needed):

```sh
bash /mnt/c/ankiswitch/switch/build_core_host.sh      # backend for Linux -> switch/dist-host
bash /mnt/c/ankiswitch/app/build_desktop.sh
bash /mnt/c/ankiswitch/app/preview.sh                 # sample collection + screenshots -> app/dist/preview
```

Host tests: `bash app/test_scripts.sh` (card JavaScript, custom scheduling,
kana, right-to-left text, async, the RWKV slowness offer; `tests/`). Check its output for compile
errors as well as failures.

## Layout

| Path | What |
| --- | --- |
| `src/main.cpp` | Startup, fonts, applet-mode warning, clean shutdown |
| `src/app.cpp` | App-wide helpers: quit, the opening screen's hold on dialogs and notifications (`holdUi`, `whenShown`, `notify`), long-text dialogs |
| `src/anki/api.cpp` | `anki::call(cmd, json)` over the backend's `ankinx_call` |
| `src/activity/` | Screens: deck list (`deck_picker`), studying (`reviewer`), deck overview, deck options, browser, statistics, settings, profiles, login, full-screen forest, year recap |
| `src/view/card_view.cpp` | litehtml's `document_container` on NanoVG: text, images, borders, links, scrolling, masks, the whiteboard |
| `src/view/card_page.cpp` | A card's page outside the study screen (the browser's preview): its scripts run and what they change is drawn |
| `src/view/` (others) | Text shaping (`shaping`, `rtl_text`), statistics charts, the forest and its heatmap, the thumb keyboard, shadowed labels |
| `src/script/card_script.cpp` | Card JavaScript: a QuickJS runtime per card on `resources/script/runtime.js` (built from `js/`) |
| `src/forest/` | Memory Forest's canvas and script threads (see `forest/README.md`) |
| `src/util/` | Sync flow and its dialogs, settings, controls and bindings, audio (SDL2_mixer, FFmpeg fallback), keyboard, kana, ruby, inline SVG, rumble, wake from sleep, updates |
| `resources/i18n/` | Interface strings: `en-US`, `pt-BR`, `pt`, `es`, `es-419`, `ja`, `zh-Hans` (Settings offers five; Portugal and Latin America follow the console); `fr` and `ru` hold only borealis' own strings |
| `resources/xml/` | borealis layouts |
| `assets/logo.png` | App logo (source, not bundled). The hbmenu icon `resources/icon/icon.jpg` (256x256 JPEG) is made from it with `bash tools/py_tools.sh tools/logo_to_icon.py app/assets/logo.png app/resources/icon/icon.jpg` |

## Design notes

- **Exit**: `main` calls the backend's `shutdown` before returning. It closes
  the collection (with a backup) and stops the tokio runtime. Without it,
  borealis' `userAppExit` tears down sockets while runtime threads are still
  polling, and the Switch shows "The software was closed because an error
  occurred". Closing from HOME closes the collection too.
- **Login**: each field gets its own keyboard, opened from a row on the login
  screen. Opening two keyboards back to back, at a length of more than 32
  characters (which forces swkbd's box layout and hides its header), left the
  second keyboard with no input field on hardware.
- **Why not the Web applet + localhost server** (the original guide's plan):
  the applet covers the app and suspends its main thread, only exists in
  title override, runs a 2016-era NetFront engine, and can't give a
  controller-first interface. Native borealis plus an embedded HTML renderer
  avoids all of that.
- **Card rendering**: see the parity table in [ROADMAP.md](ROADMAP.md).
  Maths is typeset natively (LaTeX → Typst → SVG, in the backend); card
  JavaScript runs on linkedom with the real jQuery; CSS gaps (animations,
  `filter`, some grid properties) are listed there.
- **Fonts**: card text uses the Switch Standard font (Latin + Japanese) first,
  then Chinese, Korean and symbol fonts, so Japanese kanji keep Japanese
  forms; DejaVu and Noto fonts cover the rest (emoji in one colour), and a
  deck's own `@font-face` fonts are used. Menus use the same fonts, but draw
  a text's characters one by one: `rtl::drawingOrder` puts Arabic and Hebrew
  in order for them.
- **Dialogs**: borealis' `Dialog(std::string)` puts long text on one line
  that runs off the screen; use `app::longTextDialog` for anything longer
  than a sentence.

## FSRS-7 edition (this branch)

- `src/activity/deck_options.cpp` has the fork's options: the scheduler
  choice (FSRS-6, FSRS-7, RWKV-Instant, RWKV-Curve) with its fallback, the
  RWKV and FSRS-7 sections, Optimize.
- RWKV: the deck list starts it after opening a collection and polls
  `rwkv_status` (`deck_picker.cpp`); the study screen waits for it on RWKV
  decks and times RWKV's part of each wait (`util/rwkv_speed`: the offer of
  the preset's faster options). Models in `resources/rwkv/`.
- Design and measurements: [docs/fsrs7-plan.md](../docs/fsrs7-plan.md).
