#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Test the hand-written scanner that replaces Kernel/xnu/SETUP/config/lexer.l,
# and prove the built `config` parses a machine description and writes the
# files it is supposed to. Builds into a fresh .scratch/config-test/<run>
# directory; never writes to the tree.
#
#   bash Tests/toolchain/config/run.sh

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
run="$root/.scratch/config-test/$(date +%s)-$$"
mkdir -p "$run"

fail() {
	echo "config test: $*" >&2
	exit 1
}

# The token test needs parser.h, which is a product of the build, so build
# first and compile the test against the object directory.
bash "$root/Tools/toolchain/buildtools/config/build.sh" \
	"$root/Kernel/xnu/SETUP/config" "$run/bin/config" "$run/obj" \
	> "$run/build.log" 2>&1 || { cat "$run/build.log" >&2; fail "build failed"; }
[ -x "$run/bin/config" ] || fail "build produced no config binary"

cc=${CC:-clang}
"$cc" -O1 -g0 -I"$root/Kernel/xnu/SETUP/config" -I"$run/obj" \
	-Wno-unused-parameter \
	"$root/Tests/toolchain/config/token.c" "$root/Tools/toolchain/buildtools/config/lexer.c" \
	-o "$run/token" 2> "$run/token-build.log" \
	|| { cat "$run/token-build.log" >&2; fail "token test did not compile"; }
"$run/token" || fail "scanner tokens differ from lexer.l"

# A real run: `config` reads its machine description on stdin (main.c:125) and
# the compile directory's `files` from -d <src>/conf. The machine is deliberately
# small; what is checked is that the scanner drove the real parser to a
# complete parse and that the generators wrote their outputs.
mkdir -p "$run/machine/conf" "$run/build/test"
cat > "$run/machine/MASTER.test" <<'EOF'
machine		"test"
makeoptions	DEBUG="-g"
options		MACH_ASSERT
pseudo-device	loop 1
EOF
cat > "$run/machine/conf/files" <<'EOF'
conf/files	standard
EOF
cp "$run/machine/conf/files" "$run/machine/conf/files.test"
cp "$root/Kernel/xnu/osfmk/conf/Makefile.template" "$run/machine/conf/"
cp "$root/Kernel/xnu/osfmk/conf/Makefile.template" "$run/machine/conf/Makefile.test"
"$run/bin/config" -d "$run/machine" -b test -o "$run/build" \
	"$run/machine/MASTER.test" > "$run/config.log" 2>&1 || {
	cat "$run/config.log" >&2
	fail "config exited non-zero"
}
for want in Makefile ioconf.c; do
	[ -f "$run/build/test/$want" ] || fail "config wrote no build/test/$want"
done
grep -q "MACH_ASSERT" "$run/build/test/Makefile" \
	|| fail "the parsed options did not reach the generated Makefile"

echo "config test: scanner tokens match lexer.l; config wrote Makefile and ioconf.c"
