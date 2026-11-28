#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The corresponding source of the built cores, for a binary release (GPL-3.0 section 6): run after build.sh.
#   sh tools/firmware_sources.sh SOURCES_TXT [TARBALL.tar.xz]
# SOURCES_TXT: each firmware source tree build.sh downloaded (fm1vst-src/, extra-src/, with their submodules): its
# repository and commit. TARBALL: those trees, without their git data. The build scripts (and the patches they apply)
# are this repository's own sources.
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
out=$1; tarball=$2
[ -n "$out" ] || { echo "usage: $0 SOURCES_TXT [TARBALL.tar.xz]" >&2; exit 1; }
cd "$HERE"
trees=""
for d in fm1vst-src extra-src; do [ -d "$d" ] && trees="$trees $d"; done
[ -n "$trees" ] || { echo "no firmware sources: run build.sh first" >&2; exit 1; }
{
    echo "FM1Player $(cat VERSION): sources of the firmware cores in this bundle (cores/*.fm1core)."
    echo "Each firmware keeps its own licence (see NOTICE and the LICENSE files in each source tree)."
    [ -z "$tarball" ] || echo "The source trees are published next to this bundle as $(basename "$tarball")."
    echo
    # every git tree (the .git of a submodule is a file), as: path  repository  commit
    find $trees -name .git -prune | sort | while read -r g; do
        t=$(dirname "$g")
        printf '%-60s %s %s\n' "$t" "$(git -C "$t" config --get remote.origin.url)" "$(git -C "$t" rev-parse HEAD)"
    done
} > "$out"
if [ -n "$tarball" ]; then
    cp "$out" SOURCES.txt.tmp
    tar --exclude=.git --transform 's,^SOURCES.txt.tmp$,SOURCES.txt,' -cJf "$tarball" SOURCES.txt.tmp $trees
    rm -f SOURCES.txt.tmp
fi
echo "$out${tarball:+, $tarball}"
