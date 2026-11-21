#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Ronald Summers and contributors
# Collects the Complete Corresponding Source (plugin + pinned upstream repos/submodules)
# and license texts for GPL-3.0 Section 6(d) binary releases.
set -e

HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT_BASE="$HERE/release-assets"
SRC_STAGE="$OUT_BASE/corresponding-source"

rm -rf "$SRC_STAGE"
mkdir -p "$SRC_STAGE/plugin" "$SRC_STAGE/upstreams"

copy_clean_tree() {
    src="$1"
    dst="$2"
    [ -d "$src" ] || return 0
    mkdir -p "$dst"
    tar -C "$src" --exclude='.git' -cf - . | tar -C "$dst" -xf -
}

# 1. Plugin source, shims, widget, scripts, docs, and license
for f in fm1player_lv2.c fm1core.h fm1player.map gen_ttl.py manifest.ttl Makefile \
         build.sh build_cores.sh build_extra_cores.sh LICENSE NOTICE \
         README.md SOURCE.txt ZYNTHIAN-DEVELOPERS.md; do
    [ -e "$HERE/$f" ] && cp -r "$HERE/$f" "$SRC_STAGE/plugin/"
done
for d in webcore zen1core widget scripts test; do
    [ -d "$HERE/$d" ] && copy_clean_tree "$HERE/$d" "$SRC_STAGE/plugin/$d"
done

# 2. Pinned FM1VST checkout and its initialized submodules
copy_clean_tree "$HERE/fm1vst-src" "$SRC_STAGE/upstreams/FM1VST"

# 3. Pinned extra firmware checkouts (echofield, mutabledreams, vector37, zen1)
if [ -d "$HERE/extra-src" ]; then
    for d in "$HERE/extra-src"/*; do
        [ -d "$d" ] || continue
        copy_clean_tree "$d" "$SRC_STAGE/upstreams/$(basename "$d")"
    done
fi

# 4. Create the corresponding source archive and standalone LICENSE.txt
tar -C "$OUT_BASE" -czf "$OUT_BASE/fm1player-corresponding-source.tar.gz" corresponding-source
cp "$HERE/LICENSE" "$OUT_BASE/LICENSE.txt"
