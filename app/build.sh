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

# Wrongly compiled thread-local variables close the app on the console the first
# time they are used (see the TLS flags in CMakeLists.txt): code that reads the
# thread register itself, which is zero there, or that adds the thread's address
# to itself instead of the variable's offset (x0, x0).
direct_tls="$("$DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump" -d -C build_switch/AnkiNX.elf |
    awk '/^[0-9a-f]+ </ { f = $0 }
        (/tpidr_el0/ || (tp && /x0, x0(\]|$)/)) && !seen[f]++ { print f }
        { tp = /<__aarch64_read_tp>/ }')"
if [[ -n "$direct_tls" ]]; then
    echo "error: thread-local variables compiled wrongly, would crash on the Switch:" >&2
    echo "$direct_tls" >&2
    exit 1
fi

mkdir -p "$ANKISWITCH_SRC/app/dist"
cp build_switch/AnkiNX.nro "$ANKISWITCH_SRC/app/dist/"
ls -l "$ANKISWITCH_SRC/app/dist/AnkiNX.nro"
