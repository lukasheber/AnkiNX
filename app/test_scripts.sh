#!/usr/bin/env bash
# Build the desktop preview (which includes the host tests) and run the card
# script, right-to-left text, romaji-to-kana, number window, picture, layout,
# button, RWKV speed offer and background-task tests (app/tests). Run inside
# WSL.
set -euo pipefail
source "$(dirname "$0")/../tools/env.sh"
bash "$ANKISWITCH_SRC/app/build_desktop.sh" > /dev/null
cd "$ANKISWITCH_WORK/app"
make -C build_desktop -j"${JOBS:-3}" script_test rtl_test kana_test number_test image_test layout_test card_layout_test bindings_test rwkv_speed_test async_test > /dev/null
./build_desktop/script_test resources/script/runtime.js
./build_desktop/rtl_test
./build_desktop/kana_test
./build_desktop/number_test
./build_desktop/image_test
./build_desktop/layout_test
./build_desktop/card_layout_test
./build_desktop/bindings_test
./build_desktop/rwkv_speed_test
./build_desktop/async_test

echo "All app tests passed."
