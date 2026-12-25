#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build bmake from its fetched tree with clang alone (SYSTEM-DESIGN.md S02):
# no configure, no boot-strap, no make. Called as
#   bash bmake/build.sh <src-dir> <out-binary> <obj-dir>
# the same contract as byacc/build.sh.
#
# The one thing configure would have done — config.h — is checked in next to
# this script (bmake/config.h) and copied into the object directory; its
# derivation is recorded in Tools/toolchain/bmake/_PROVENANCE. The real binary
# and the mk/ it reads are installed beside the wrapper, so the entry carries
# its own system rules and a rebuild matches it byte for byte.

set -euo pipefail

if [ "$#" -ne 3 ]; then
	echo "usage: $0 <src-dir> <out-binary> <obj-dir>" >&2
	exit 2
fi

src=$1
out=$2
obj=$3

[ -f "$src/main.c" ] || { echo "error: $src is missing; fetch the tree first (fetch.sh)" >&2; exit 1; }
[ -f "$src/mk/sys.mk" ] || { echo "error: $src/mk/sys.mk is missing; the mk/ directory is what makes bmake usable without -r" >&2; exit 1; }

if [ -e "$out" ]; then
	echo "error: $out exists; build into a new directory" >&2
	exit 1
fi
mkdir -p "$(dirname "$out")" "$obj"

cp "$(dirname "$0")/config.h" "$obj/config.h"

CFLAGS=(-O2 -g0 -fuse-ld=lld "-ffile-prefix-map=$src=/bmake" "-ffile-prefix-map=$obj=/bmake-obj" -I"$src" -I"$src/lst.lib" -I"$obj" -DHAVE_CONFIG_H)

# make.h:467 defines `FILE *debug_file` in a header every unit includes; the
# 2020 upstream still built because C compilers merged common blocks. Clang's
# default is -fno-common, so build the way upstream effectively did.
objs=()
for c in "$src"/*.c "$src"/lst.lib/*.c; do
	o="$obj/$(basename "${c%.c}").o"
	objs+=("$o")
	clang "${CFLAGS[@]}" -fcommon -c "$c" -o "$o"
done

prefix=$(cd "$(dirname "$out")/.." && pwd)
mkdir -p "$prefix/libexec" "$prefix/share"
cp -a "$src/mk" "$prefix/share/mk"
clang "${CFLAGS[@]}" -fcommon "${objs[@]}" -o "$prefix/libexec/bmake-real"

# The wrapper resolves its own directory, so the entry can be moved and a
# rebuild produces the same bytes; -m names the mk/ installed beside it.
cat > "$out" <<'EOF'
#!/bin/bash
here=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
exec "$here/libexec/bmake-real" -m "$here/share/mk" "$@"
EOF
chmod +x "$out"
