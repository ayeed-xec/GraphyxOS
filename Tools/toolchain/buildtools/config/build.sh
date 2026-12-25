# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Build XNU's `config` (Kernel/xnu/SETUP/config) as a stage-1 host tool:
# parser.y through the already-built byacc, lexer.c is the hand-written
# scanner that replaces lexer.l (see the header of lexer.c for why). Called as
#   bash config/build.sh <src-dir> <out-binary> <obj-dir>
# the same contract as byacc/build.sh and bmake/build.sh.
#
# Nothing is run from the tree's own Makefile: it includes XNU's makedefs and
# wants Apple's SDK, codesign and a lex, none of which exist here (S02).

set -euo pipefail

if [ "$#" -ne 3 ]; then
	echo "usage: $0 <src-dir> <out-binary> <obj-dir>" >&2
	exit 2
fi

src=$(cd "$1" && pwd)
out=$2
obj=$3
here=$(cd "$(dirname "$0")" && pwd)

[ -f "$src/parser.y" ] || { echo "error: $src is missing; the tree is Kernel/xnu/SETUP/config" >&2; exit 1; }
[ -f "$here/lexer.c" ] || { echo "error: $here/lexer.c is missing; it replaces lexer.l" >&2; exit 1; }

if [ -e "$out" ]; then
	echo "error: $out exists; build into a new directory" >&2
	exit 1
fi
mkdir -p "$(dirname "$out")" "$obj"

byacc=$(command -v byacc || true)
[ -n "$byacc" ] || { echo "error: byacc is required to build config" >&2; exit 1; }

# parser.h is the name every source includes (main.c:63 and friends): -o names
# the parser parser.c, and byacc derives the header name from it.
(cd "$obj" && byacc -d -o parser.c "$src/parser.y")

CFLAGS="-O2 -g0 -fuse-ld=lld -ffile-prefix-map=$src=/config -ffile-prefix-map=$obj=/config-obj -DYY_NO_INPUT -I$src -I$obj"

# lexer.c is ours and lives next to this script, not in the vendored tree.
objs=()
for c in "$src"/externs.c "$src"/main.c "$src"/mkheaders.c "$src"/mkioconf.c \
	"$src"/mkmakefile.c "$src"/openp.c "$src"/searchp.c; do
	o="$obj/$(basename "${c%.c}").o"
	objs+=("$o")
	clang $CFLAGS -c "$c" -o "$o"
done
for c in "$here/lexer.c" "$obj/parser.c"; do
	o="$obj/$(basename "${c%.c}").o"
	objs+=("$o")
	clang $CFLAGS -c "$c" -o "$o"
done

clang $CFLAGS "${objs[@]}" -o "$out"
