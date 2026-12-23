#!/usr/bin/env bash
# Manage the patched crates in switch/vendor (see switch/vendor.lst).
#
#   vendor.sh apply [dir...]  Recreate vendor dirs from pristine sources (crates.io, or GitHub)
#                             + switch/patches/<dir>.patch (destroys local edits).
#   vendor.sh save  [dir...]  Regenerate switch/patches/<dir>.patch from the
#                             current vendor dir (run after editing vendor code).
#   vendor.sh port <dir> <new-version>
#                             Re-apply <dir>'s patch onto a new upstream version.
set -euo pipefail
source "$(dirname "$0")/../../tools/env.sh"
SW="$ANKISWITCH_SRC/switch"
PRISTINE="$ANKISWITCH_WORK/pristine"
mkdir -p "$PRISTINE" "$SW/patches"

entries() { grep -vE '^\s*(#|$)' "$SW/vendor.lst"; }

pristine() { # name version [github] -> path of unpacked upstream source
    local name=$1 ver=$2 git=${3:-} dst="$PRISTINE/$1-$2"
    if [[ ! -d "$dst" && -n "$git" ]]; then # owner/repo/folder, at the tag <version>
        local owner repo folder tmp
        IFS=/ read -r owner repo folder <<< "$git"
        tmp=$(mktemp -d)
        curl -sSfL "https://codeload.github.com/$owner/$repo/tar.gz/refs/tags/$ver" |
            tar -xz -C "$tmp" --strip-components=1
        mv "$tmp/$folder" "$dst"
        rm -rf "$tmp"
    elif [[ ! -d "$dst" ]]; then
        curl -sSfL "https://static.crates.io/crates/$name/$name-$ver.crate" | tar -xz -C "$PRISTINE"
    fi
    echo "$dst"
}

selected() { # filter manifest by dir names given on the command line
    if [[ $# -eq 0 ]]; then entries; else
        for d in "$@"; do entries | awk -v d="$d" '$3 == d'; done
    fi
}

save_one() {
    local name=$1 ver=$2 dir=$3 src out
    src=$(pristine "$name" "$ver" "${4:-}")
    out="$SW/patches/$dir.patch"
    # Paths relative to the crate root; ignore cargo metadata files.
    (cd "$PRISTINE" && diff -ruN --exclude=.cargo-ok --exclude=.cargo_vcs_info.json \
        "$name-$ver" "$SW/vendor/$dir" |
        sed -E -e "s|^--- $name-$ver/([^\t]*).*|--- a/\1|" \
               -e "s|^\+\+\+ $SW/vendor/$dir/([^\t]*).*|+++ b/\1|" \
               -e "s|^diff -ruN .*$name-$ver/(.*) $SW/vendor/$dir/.*|diff -ruN a/\1 b/\1|") > "$out" || true
    echo "saved $out ($(grep -c '^@@' "$out") hunks)"
}

apply_one() {
    local name=$1 ver=$2 dir=$3 src
    src=$(pristine "$name" "$ver" "${4:-}")
    rm -rf "$SW/vendor/$dir"
    cp -r "$src" "$SW/vendor/$dir"
    if [[ -s "$SW/patches/$dir.patch" ]]; then
        patch -s -p1 -d "$SW/vendor/$dir" < "$SW/patches/$dir.patch"
    fi
    echo "applied $dir ($name $ver)"
}

cmd=${1:-}; shift || true
case "$cmd" in
    apply) selected "$@" | while read -r n v d g; do apply_one "$n" "$v" "$d" "$g"; done ;;
    save)  selected "$@" | while read -r n v d g; do save_one "$n" "$v" "$d" "$g"; done ;;
    port)
        d=$1 newver=$2
        read -r n _ _ g < <(entries | awk -v d="$d" '$3 == d')
        sed -i "s/^\($n\s\+\)[0-9.]\+\(\s\+$d\)\b/\1$newver\2/" "$SW/vendor.lst"
        apply_one "$n" "$newver" "$d" "$g" ;;
    *) sed -n '2,10p' "$0"; exit 1 ;;
esac
