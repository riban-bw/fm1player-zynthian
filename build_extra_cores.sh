#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Ronald Summers and contributors
# Builds four more cores into ./cores, from each firmware's own source, at the commits pinned below:
#   echofield     https://github.com/Philip-Bos/echofield-fm1   (fm1-base app: its browser emulator, built natively)
#   mutabledreams https://github.com/kidbee85-beep/mutable-dreams (same)
#   vector37      https://github.com/genkigenki/Vector37        (its FM-1 panel simulation)
#   zen1          https://github.com/aceyprime/zen-1            (its firmware app + a platform layer)
#   sh build_extra_cores.sh                 all four
#   sh build_extra_cores.sh zen1 vector37   only those
# Needs: git build-essential python3 python3-pil python3-fonttools   (apt install ...)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/extra-src
OUT=$HERE/cores
mkdir -p "$SRC" "$OUT"
[ $# -gt 0 ] || set -- echofield mutabledreams vector37 zen1

fetch() {   # name url commit
    if [ ! -d "$SRC/$1/.git" ]; then
        mkdir -p "$SRC/$1"
        git -C "$SRC/$1" init -q
        git -C "$SRC/$1" remote add origin "$2"
    fi
    git -C "$SRC/$1" fetch -q --depth 1 origin "$3"
    git -C "$SRC/$1" checkout -q -f FETCH_HEAD
}

for c in "$@"; do
    echo "== $c"
    case "$c" in
    echofield)
        fetch echofield https://github.com/Philip-Bos/echofield-fm1 0047107189fe335c389cdbf878c764c632bc3d02
        GIT_LFS_SKIP_SMUDGE=1 git -C "$SRC/echofield" submodule update --init --depth 1 base
        python3 "$HERE/webcore/build_webcore.py" "$SRC/echofield" echofield "Echofield" "0047107" \
            "https://github.com/Philip-Bos/echofield-fm1" "MIT AND MPL-2.0" "$OUT" \
            "Echofield by Philip Bos (MIT). Built on fm1-base and felucca-bsp (MPL-2.0); fonts SIL OFL 1.1."
        ;;
    mutabledreams)
        fetch mutabledreams https://github.com/kidbee85-beep/mutable-dreams faf56b957b42998dbf12b4b20c58f5ba93f62d58
        GIT_LFS_SKIP_SMUDGE=1 git -C "$SRC/mutabledreams" submodule update --init --depth 1 base
        W=$SRC/mutabledreams/build-wasi; mkdir -p "$W/bin"
        cp "$HERE/webcore/emcc_native.py" "$W/bin/clang"; cp "$HERE/webcore/emcc_native.py" "$W/bin/clang++"
        chmod +x "$W/bin/clang" "$W/bin/clang++"
        DEFS="-DFM1WEB_ID=\"mutabledreams\"|-DFM1WEB_NAME=\"Mutable Dreams\"|-DFM1WEB_VERSION=\"faf56b9\"|-DFM1WEB_URL=\"https://github.com/kidbee85-beep/mutable-dreams\"|-DFM1WEB_LICENSE=\"GPL-3.0-only AND MIT AND MPL-2.0\"|-DFM1WEB_CREDITS=\"Mutable Dreams by kidbee85-beep (GPL-3.0-only). Includes Mutable Instruments Plaits, Rings and Elements by Emilie Gillet (MIT); fm1-base and felucca-bsp (MPL-2.0); Nunito (SIL OFL 1.1).\""
        # (the build's last step, the wasm post-link, reports a missing app: the core is already written by then)
        WASI_SDK="$W" FM1WEB_SHIM="$HERE/webcore/fm1web_shim.c" FM1WEB_API="$HERE" FM1WEB_OUT="$OUT" FM1WEB_DEFS="$DEFS" \
            python3 "$SRC/mutabledreams/tools/build_local.py" web || true
        if [ ! -f "$OUT/mutabledreams.fm1core" ]; then
            echo "error: mutabledreams.fm1core was not produced" >&2
            exit 1
        fi
        ;;
    vector37)
        fetch vector37 https://github.com/genkigenki/Vector37 08742a4198f99e2db2846b00b70ed6808239c447
        V=$SRC/vector37; mkdir -p "$V/build/gen"
        python3 "$V/tools/gen_tables.py" "$V/build/gen/mk_tables.h" >/dev/null
        python3 "$V/tools/gen_font.py" "$V/build/gen/felucca_font.h" >/dev/null
        cc -shared -fPIC -O2 -std=gnu11 -w -fvisibility=hidden -DV37_VERSION='"08742a4"' \
            -DV37_URL='"https://github.com/genkigenki/Vector37"' -I"$V/build/gen" -I"$V/tests" -I"$V/firmware/src" -I"$HERE" \
            -o "$OUT/vector37.fm1core" "$HERE/webcore/fm1v37_shim.c" -lm
        ;;
    zen1)
        fetch zen1 https://github.com/aceyprime/zen-1 ec9295233ea64ddac224b58b4d07216706c1b8ee
        Z=$SRC/zen1; mkdir -p "$Z/build/gen"
        python3 "$Z/tools/gen_font.py" "$Z/build/gen/felucca_font.h" >/dev/null
        cc -shared -fPIC -O2 -ffp-contract=off -std=gnu99 -w -fvisibility=hidden -DOM_HOST -DFM_HOST -DZEN1_VERSION='"1.2"' \
            -DZEN1_URL='"https://github.com/aceyprime/zen-1"' -I"$Z" -I"$Z/firmware/src" -I"$Z/firmware/src/dsp" \
            -I"$Z/build/gen" -I"$HERE" -o "$OUT/zen1.fm1core" "$HERE/zen1core/zen1_core.c" "$Z/firmware/src/dsp/fumi.c" -lm
        ;;
    *) echo "unknown core $c"; exit 1 ;;
    esac
done
rm -f "$OUT"/*.shim.o
ls -l "$OUT"/*.fm1core
