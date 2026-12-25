#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The byacc skeleton patch (Tools/toolchain/buildtools/byacc/patches): a parser
# generated from a grammar that defines realloc as a three-argument macro — the
# shape both XNU grammars have — must compile and grow its stack. The same
# grammar through the unpatched tree must not compile, which is what makes this
# test red without the patch rather than only green with it.

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
work=$(mktemp -d "$root/.scratch/byacc-realloc/run.XXXXXX" 2>/dev/null || {
	mkdir -p "$root/.scratch/byacc-realloc"
	mktemp -d "$root/.scratch/byacc-realloc/run.XXXXXX"
})
src="$root/build/vendor/byacc"
byacc_build="$root/Tools/toolchain/buildtools/byacc/build.sh"
grammar="$root/Tests/toolchain/byacc-realloc/grammar.y"

[ -f "$src/main.c" ] || {
	echo "byacc-realloc: $src holds no byacc; fetch the tree first (Tools/toolchain/buildtools/fetch.sh)" >&2
	exit 1
}

mkdir -p "$work/patched" "$work/pristine"

# patchseries applies the series; build it here so the test does not depend on which
# buildtools cache a run happens to have.
clang -O2 -std=gnu11 -Wall -Wextra -Werror -o "$work/patchseries" "$root/Manifests/mig/patchseries.c"

PATCHSERIES="$work/patchseries" bash "$byacc_build" "$src" "$work/patched/byacc" "$work/obj-patched"

# The same sources with no series: the red side.
(cd "$src" && clang -O2 -g0 -DHAVE_CONFIG_H -I"$root/Tools/toolchain/buildtools/byacc" -I. \
	-o "$work/pristine/byacc" closure.c error.c graph.c lalr.c lr0.c main.c mkpar.c \
	mstring.c output.c reader.c yaccpar.c symtab.c verbose.c warshall.c)

(cd "$work" && "$work/patched/byacc" -o patched.c "$grammar")
(cd "$work" && "$work/pristine/byacc" -o pristine.c "$grammar")

# The skeleton the patch is for: the parser it writes hands the growth to
# (realloc), so the grammar's macro cannot take the call.
grep -q '(realloc)(' "$work/patched.c" || {
	echo "byacc-realloc: the patched parser still calls realloc bare" >&2
	exit 1
}

clang -O2 -std=gnu11 -Wall -Wextra -Werror -fuse-ld=lld -o "$work/parse-patched" "$work/patched.c"
"$work/parse-patched"

# Patch 02: the same parser over an allocator that needs the old size. The
# skeleton passes it to YYSTACK_REALLOC, and the grammar's allocator exits 1 on
# a size that is not the one it handed out.
grep -q 'YYSTACK_REALLOC(data->s_base,' "$work/patched.c" || {
	echo "byacc-realloc: the patched parser does not grow its stack through YYSTACK_REALLOC" >&2
	exit 1
}
clang -O2 -std=gnu11 -Wall -Wextra -Werror -DSIZED -fuse-ld=lld -o "$work/parse-sized" "$work/patched.c"
"$work/parse-sized"

code=0
clang -O2 -std=gnu11 -fuse-ld=lld -o "$work/parse-unpatched" "$work/pristine.c" 2>"$work/pristine.err" || code=$?
if [ "$code" -eq 0 ]; then
	echo "byacc-realloc: the unpatched skeleton compiled; the test proves nothing" >&2
	exit 1
fi
grep -q 'realloc' "$work/pristine.err" || {
	echo "byacc-realloc: the unpatched parser failed for another reason:" >&2
	cat "$work/pristine.err" >&2
	exit 1
}

echo "byacc-realloc: patched parser builds and runs, unpatched refused"
