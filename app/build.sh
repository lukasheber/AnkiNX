#!/usr/bin/env bash
# Build AnkiNX.nro (run inside WSL). Needs switch/dist/libanki_switch_core.a
# (switch/build_core.sh) and app/library (tools/fetch_frontend_deps.sh).
# Output: app/dist/AnkiNX.nro
set -euo pipefail
source "$(dirname "$0")/../tools/env.sh"
bash "$ANKISWITCH_SRC/tools/sync.sh"
[[ -f "$ANKISWITCH_WORK/switch/dist/libanki_switch_core.a" ]] ||
    { echo "error: run switch/build_core.sh first" >&2; exit 1; }

cd "$ANKISWITCH_WORK/app"
cmake -B build_switch -DPLATFORM_SWITCH=ON -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Release}"
make -C build_switch -j"${JOBS:-3}" AnkiNX.nro

# Code that reads the thread register itself closes the app on the console the
# first time it runs: the register is zero there (see -mtp=soft in CMakeLists.txt).
direct_tls="$("$DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump" -d -C build_switch/AnkiNX.elf |
    awk '/^[0-9a-f]+ </ { f = $0 } /tpidr_el0/ && !seen[f]++ { print f }')"
if [[ -n "$direct_tls" ]]; then
    echo "error: compiled without -mtp=soft, would crash on the Switch:" >&2
    echo "$direct_tls" >&2
    exit 1
fi

mkdir -p "$ANKISWITCH_SRC/app/dist"
cp build_switch/AnkiNX.nro "$ANKISWITCH_SRC/app/dist/"
ls -l "$ANKISWITCH_SRC/app/dist/AnkiNX.nro"
