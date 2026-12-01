#!/usr/bin/env bash
# Move every crates.io copy of a vendored crate (switch/vendor) in a crate's
# Cargo.lock to the vendored version, so cargo uses our [patch] entries
# (otherwise it parks them under [[patch.unused]]). Idempotent.
#
# Used by the Switch build and the PC builds alike, so both resolve the same
# lockfile: if they differ (say tokio 1.54.1 for the PC, 1.53.3 for the Switch)
# each build that follows the other recompiles Anki from scratch.
#
# Usage: pin_vendored.sh <crate dir>   (needs tools/env.sh sourced)
set -euo pipefail
CRATE=$1

registry_versions() { # name -> versions of that crate sourced from crates.io
    awk -v n="$1" 'BEGIN { RS = ""; FS = "\n" }
        $0 ~ "\nname = \"" n "\"\n" && /source = "registry/ {
            for (i = 1; i <= NF; i++) if ($i ~ /^version = /) { gsub(/version = |"/, "", $i); print $i } }' \
        "$CRATE/Cargo.lock"
}
semver_series() { # 0.3.3 -> 0.3, 1.53.3 -> 1
    local IFS=.; set -- $1
    [[ $1 == 0 ]] && echo "0.$2" || echo "$1"
}
for dir in "$ANKISWITCH_WORK"/switch/vendor/*/; do
    name=$(sed -n 's/^name = "\(.*\)"/\1/p' "$dir/Cargo.toml" | head -1)
    ver=$(sed -n 's/^version = "\(.*\)"/\1/p' "$dir/Cargo.toml" | head -1)
    for old in $(registry_versions "$name"); do
        [[ $(semver_series "$old") == $(semver_series "$ver") ]] || continue
        echo "pinning $name $old -> $ver (vendored)"
        (cd "$CRATE" && cargo +"$RUST_NIGHTLY" update -q -p "$name@$old" --precise "$ver")
    done
done
