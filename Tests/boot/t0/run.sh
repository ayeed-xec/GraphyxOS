#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# T0: a static Mach-O that opens /dev/console, reads argv and envp off the
# stack the kernel built, prints both and exits 42. This harness builds it for
# both Darwin targets and judges the artifact by what XNU's exec requires of a
# program that runs with no dyld (bsd/kern/mach_loader.c): MH_EXECUTE, not
# MH_DYLDLINK, entered through LC_UNIXTHREAD at _start, no LC_MAIN (which
# makes the kernel look for dyld), no LC_LOAD_DYLINKER or any other load
# command only dyld reads, and a __PAGEZERO the kernel accepts.
#
# LLVM's ld64.lld cannot link such a program: it ignores -static and always
# emits LC_MAIN and LC_LOAD_DYLINKER (ADR-34). The linker is therefore Apple's
# ld64, built as a stage-1 tool (Tools/toolchain/ld64.sh). It is taken from
# APPLE_LD64 when that is set and else from the tool's cache entry; when neither
# is there the run fails and says so, because a T0 linked any other way is
# not the program the boot needs.
#
# Executing T0 is the boot's job (macOS itself refuses a static user binary);
# this harness judges the file. What it judges is what mach_loader.c requires
# of the file; whether exec accepts it also depends on the kernel config.
# parse_machfile (bsd/kern/mach_loader.c, MH_EXECUTE case) accepts an
# MH_EXECUTE without MH_DYLDLINK for CPU_TYPE_X86_64 in every config, but for
# any other cputype only when the kernel is built DEVELOPMENT or DEBUG; a
# RELEASE kernel (Kernel/make.sh builds KERNEL_CONFIGS=RELEASE) returns
# LOAD_FAILURE. The arm64 artifact therefore runs only under a DEVELOPMENT
# kernel, or with a patchseries from the kernel lane that admits static arm64
# executables; until one of those exists the arm64 checks prove the file's
# form, not that our kernel would exec it.
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
[ -n "${T0_BUILD_DIR:-}" ] || T0_BUILD_DIR=$(mktemp -d "${TMPDIR:-/tmp}/t0.XXXXXX")
mkdir -p "$T0_BUILD_DIR"

stage1=${HOME}/.cache/graphyx/LLVM-22.1.6-macOS-ARM64/bin
compiler=${STAGE1_CC:-$stage1/clang}
[ -x "$compiler" ] || compiler=$(command -v clang)
dumper=${OBJDUMP:-$stage1/llvm-objdump}
[ -x "$dumper" ] || dumper=$(command -v llvm-objdump)

linker=${APPLE_LD64:-}
if [ -z "$linker" ]; then
	tools=$(bash "$ROOT/Tools/toolchain/ld64.sh" --print-bin 2>/dev/null) || tools=""
	linker=${tools:+$tools/ld64}
fi
if [ -z "$linker" ] || [ ! -x "$linker" ]; then
	echo "t0: linker not built: no ld64 at ${linker:-the cache entry Tools/toolchain/ld64.sh names}" >&2
	echo "t0: build it with Tools/toolchain/ld64.sh, or set APPLE_LD64 to an Apple ld64" >&2
	echo "t0: 0 checks passed, 1 failed"
	exit 1
fi

read -r version <"$ROOT/Tools/forge/deployment-version"

passed=0
failed=0

check() {
	if [ "$2" = ok ]; then
		printf 'ok   - %s\n' "$1"
		passed=$((passed + 1))
	else
		printf 'FAIL - %s: %s\n' "$1" "$2" >&2
		failed=$((failed + 1))
	fi
}

says() {
	if printf '%s\n' "$1" | grep -q -E -- "$2"; then echo ok; else echo "output lacks $2"; fi
}

lacks() {
	local found
	if found=$(printf '%s\n' "$1" | grep -o -E -m1 -- "$2"); then
		echo "the image has $found"
	else
		echo ok
	fi
}

for arch in arm64 x86_64; do
	target=$arch-graphyx-macosx$version
	bin=$T0_BUILD_DIR/t0-$arch
	if [ "$arch" = arm64 ]; then
		echo "t0: arm64: exec of a static MH_EXECUTE needs a DEVELOPMENT/DEBUG kernel or a kernel-lane patchseries (mach_loader.c); RELEASE refuses it"
	fi

	# -Wl,-Z: without it ld64 searches the build host's own library
	# directories. -static is the request ld64 honours and ld64.lld ignores.
	if out=$("$compiler" --target="$target" -static -nostdlib -fno-stack-protector \
		-std=gnu11 -Wall -Wextra -Werror -Wshadow -Wconversion \
		--ld-path="$linker" -Wl,-Z -Wl,-e,_start \
		-o "$bin" "$HERE/start.S" "$HERE/t0.c" 2>&1) && [ -z "$out" ]; then
		check "$arch: builds and links with ld64 without a warning" ok
	else
		check "$arch: builds and links with ld64 without a warning" "$(printf '%s\n' "$out" | head -3)"
		[ -f "$bin" ] || continue
	fi

	image=$("$dumper" --macho --private-headers "$bin")
	header=$(printf '%s\n' "$image" | grep -m1 'MH_MAGIC_64')
	want=$([ "$arch" = arm64 ] && echo ARM64 || echo X86_64)
	check "$arch: cputype is $want" "$(says "$header" "MH_MAGIC_64 +$want ")"
	check "$arch: filetype is MH_EXECUTE" "$(says "$header" ' EXECUTE ')"
	check "$arch: links with no undefined symbols" "$(says "$header" 'NOUNDEFS')"
	check "$arch: not marked for dyld (no MH_DYLDLINK)" "$(lacks "$header" 'DYLDLINK')"
	check "$arch: names no dynamic linker (no LC_LOAD_DYLINKER)" \
		"$(lacks "$image" 'LC_LOAD_DYLINKER|LC_ID_DYLINKER|LC_DYLD_ENVIRONMENT')"
	check "$arch: no LC_MAIN, which only dyld can enter" "$(lacks "$image" 'LC_MAIN')"
	check "$arch: no load command for dyld to act on" \
		"$(lacks "$image" 'LC_[A-Z_]*DYLIB|LC_DYLD_INFO(_ONLY)?|LC_DYLD_CHAINED_FIXUPS|LC_DYLD_EXPORTS_TRIE')"
	check "$arch: entered through LC_UNIXTHREAD" "$(says "$image" 'cmd LC_UNIXTHREAD')"

	# The thread state's program counter is where the kernel starts the
	# program; it has to be _start.
	symbols=$("$dumper" -t "$bin")
	entry=""
	while read -r address rest; do
		case "$rest" in *" _start") entry=$address ;; esac
	done <<<"$symbols"
	register=$([ "$arch" = arm64 ] && echo pc || echo rip)
	if [ -n "$entry" ]; then
		check "$arch: LC_UNIXTHREAD starts at _start" "$(says "$image" " $register +0x$entry")"
	else
		check "$arch: LC_UNIXTHREAD starts at _start" "no _start in the symbol table"
	fi
	# XNU refuses a 64-bit program without a hard page zero; ld64 gives a
	# main executable 4 GB of it.
	check "$arch: __PAGEZERO covers the low 4 GB" \
		"$(says "$(printf '%s\n' "$image" | grep -A2 'segname __PAGEZERO')" 'vmsize 0x0000000100000000')"

	code=$("$dumper" -d --no-show-raw-insn --print-imm-hex "$bin")
	trap=$([ "$arch" = arm64 ] && echo 'svc' || echo 'syscall')
	check "$arch: _start traps to the kernel ($trap)" "$(says "$code" "$trap")"
	check "$arch: the entry feeds the stack to t0_main" "$(says "$code" '_t0_main')"
	# BSD call 5 is open (bsd/kern/syscalls.master), numbered the way the
	# architecture's trap takes it (Docs/spec/syscall/trap.md).
	# Patterns for grep -E: a literal dollar sign on x86_64, an end of line on arm64.
	# shellcheck disable=SC2016
	number=$([ "$arch" = arm64 ] && echo 'x16, #0x5( |$)' || echo '\$0x2000005, %eax')
	if grep -a -q '/dev/console' "$bin"; then
		check "$arch: opens /dev/console itself" "$(says "$code" "$number")"
	else
		check "$arch: opens /dev/console itself" "the image has no /dev/console path"
	fi
done

printf 't0: %d checks passed, %d failed\n' "$passed" "$failed"
[ "$failed" -eq 0 ]
