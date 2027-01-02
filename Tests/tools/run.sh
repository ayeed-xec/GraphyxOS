#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
# Every run works in a new directory and leaves it for the user to remove,
# since a test deletes nothing (AGENTS.md); the last line names it.
WORK=$(mktemp -d "${TMPDIR:-/tmp}/forge-host-tools.XXXXXX")

CFLAGS=(-O2 -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Werror -fuse-ld=lld)
clang "${CFLAGS[@]}" -o "$WORK/patchseries" "$ROOT/Manifests/mig/patchseries.c" || exit 1
clang "${CFLAGS[@]}" -o "$WORK/mkfat" "$ROOT/Boot/mkfat/mkfat.c" || exit 1
clang "${CFLAGS[@]}" -o "$WORK/elf2pe" "$ROOT/Boot/elf2pe/elf2pe.c" || exit 1
clang "${CFLAGS[@]}" -o "$WORK/mkkernel" "$ROOT/Boot/mkkernel/mkkernel.c" || exit 1

passed=0
failed=0

ok() {
	passed=$((passed + 1))
}

bad() {
	echo "FAIL: $1" >&2
	failed=$((failed + 1))
}

# next_out: point $out at a new file for the next case's output, so no case
# writes over another's.
next_out() {
	out=$(mktemp "$WORK/out.XXXXXX")
}

expect_ok() {
	local name=$1
	shift
	next_out
	if "$@" >"$out" 2>&1; then ok; else bad "$name: exited non-zero: $(cat "$out")"; fi
}

expect_fail() {
	local name=$1
	shift
	next_out
	if "$@" >"$out" 2>&1; then bad "$name: accepted bad input"; else ok; fi
}

# rewrite <file> <old> <new>: replace every literal occurrence, in place.
rewrite() {
	local file=$1 old=$2 new=$3 content
	content=$(cat "$file" && printf x)
	content=${content%x}
	printf '%s' "${content//"$old"/"$new"}" >"$file"
}

le16() {
	od -An -tu2 -j"$2" -N2 "$1" | tr -d ' '
}

le32() {
	od -An -tu4 -j"$2" -N4 "$1" | tr -d ' '
}

test_patchseries() {
	local d=$WORK/t-patchseries
	mkdir -p "$d/tree/src"
	printf 'one\ntwo\nthree\n' >"$d/tree/src/a.txt"
	cat >"$d/good.patch" <<'EOF'
--- a/src/a.txt	2026-01-01
+++ b/src/a.txt	2026-01-01
@@ -1,3 +1,3 @@
 one
-two
+TWO
 three
EOF
	expect_ok "patchseries applies hunk" env -C "$d/tree" "$WORK/patchseries" -p1 "$d/good.patch"
	if [[ "$(cat "$d/tree/src/a.txt")" == $'one\nTWO\nthree' ]]; then ok; else bad "patchseries output content"; fi

	expect_fail "patchseries rejects reapply" env -C "$d/tree" "$WORK/patchseries" -p1 "$d/good.patch"

	cp "$d/good.patch" "$d/dotdot.patch"
	rewrite "$d/dotdot.patch" 'a/src/a.txt' 'a/../escape.txt'
	rewrite "$d/dotdot.patch" 'b/src/a.txt' 'b/../escape.txt'
	expect_fail "patchseries rejects .." env -C "$d/tree" "$WORK/patchseries" -p1 "$d/dotdot.patch"
	if [[ ! -e "$d/escape.txt" ]]; then ok; else bad "patchseries wrote outside the tree"; fi

	cp "$d/good.patch" "$d/abs.patch"
	rewrite "$d/abs.patch" 'a/src/a.txt' '/etc/passwd'
	rewrite "$d/abs.patch" 'b/src/a.txt' '/etc/passwd'
	expect_fail "patchseries rejects absolute path" env -C "$d/tree" "$WORK/patchseries" -p0 "$d/abs.patch"

	expect_fail "patchseries rejects -p junk" env -C "$d/tree" "$WORK/patchseries" -p1x "$d/good.patch"
	expect_fail "patchseries rejects negative -p" env -C "$d/tree" "$WORK/patchseries" -p -1 "$d/good.patch"
	expect_fail "patchseries rejects missing patch" env -C "$d/tree" "$WORK/patchseries" -p1 "$d/none.patch"

	cat >"$d/add.patch" <<'EOF'
--- /dev/null
+++ b/src/deep/new.txt
@@ -0,0 +1,2 @@
+alpha
+beta
EOF
	expect_ok "patchseries creates a new file" env -C "$d/tree" "$WORK/patchseries" -p1 "$d/add.patch"
	if [[ "$(cat "$d/tree/src/deep/new.txt" 2>/dev/null)" == $'alpha\nbeta' ]]; then ok; else bad "patchseries new file content"; fi
	expect_fail "patchseries refuses to overwrite" env -C "$d/tree" "$WORK/patchseries" -p1 "$d/add.patch"
}

test_mkfat() {
	local d=$WORK/t-mkfat
	mkdir -p "$d"
	head -c 70000 /dev/urandom >"$d/big"
	printf 'kernel' >"$d/small"

	expect_ok "mkfat builds image" "$WORK/mkfat" "$d/esp.img" 16 EFI/BOOT/BOOTRISCV64.EFI "$d/big" kernel "$d/small"
	if [[ $(wc -c <"$d/esp.img") -eq $((16 * 1024 * 1024)) ]]; then ok; else bad "mkfat image size"; fi
	if [[ "$(le16 "$d/esp.img" 510)" -eq 43605 ]]; then ok; else bad "mkfat boot signature"; fi
	if [[ "$(le16 "$d/esp.img" 512)" -eq 65528 && "$(le16 "$d/esp.img" 514)" -eq 65535 ]]; then ok; else bad "mkfat FAT[0]/FAT[1] media and EOC"; fi

	local fat_sectors
	fat_sectors=$(le16 "$d/esp.img" 22)
	if cmp -s <(dd if="$d/esp.img" bs=512 skip=1 count="$fat_sectors" 2>/dev/null) \
		<(dd if="$d/esp.img" bs=512 skip=$((1 + fat_sectors)) count="$fat_sectors" 2>/dev/null); then ok; else bad "mkfat FAT copies match"; fi

	if LC_ALL=C grep -aq 'BOOTRI~1EFI' "$d/esp.img"; then ok; else bad "mkfat short name for long file"; fi
	if od -An -c -v "$d/esp.img" | tr -d ' \n' | grep -q 'B\\0O\\0O\\0T\\0R\\0'; then ok; else bad "mkfat long name entry"; fi

	expect_ok "mkfat is deterministic" "$WORK/mkfat" "$d/esp2.img" 16 EFI/BOOT/BOOTRISCV64.EFI "$d/big" kernel "$d/small"
	if cmp -s "$d/esp.img" "$d/esp2.img"; then ok; else bad "mkfat output not reproducible"; fi

	expect_fail "mkfat rejects .." "$WORK/mkfat" "$d/x.img" 16 ../evil "$d/small"
	expect_fail "mkfat rejects absolute path" "$WORK/mkfat" "$d/x.img" 16 /evil "$d/small"
	expect_fail "mkfat rejects deep path" "$WORK/mkfat" "$d/x.img" 16 A/B/C/D "$d/small"
	expect_fail "mkfat rejects overlong name" "$WORK/mkfat" "$d/x.img" 16 "EFI/BOOT/A.$(printf 'B%.0s' {1..300})" "$d/small"
	expect_fail "mkfat rejects size 0" "$WORK/mkfat" "$d/x.img" 0 kernel "$d/small"
	expect_fail "mkfat rejects size junk" "$WORK/mkfat" "$d/x.img" 16mb kernel "$d/small"
	expect_fail "mkfat rejects too-small FAT16" "$WORK/mkfat" "$d/x.img" 1 kernel "$d/small"
	expect_fail "mkfat rejects empty file" "$WORK/mkfat" "$d/x.img" 16 kernel /dev/null
	expect_fail "mkfat rejects missing file" "$WORK/mkfat" "$d/x.img" 16 kernel "$d/none"

	# A linked xnu kernel is larger than the old 16 MiB per-file cap.
	head -c 17825792 /dev/zero >"$d/k17"
	printf 'K17M' | dd of="$d/k17" bs=1 seek=17000000 conv=notrunc status=none 2>/dev/null
	expect_ok "mkfat accepts a file over 16 MiB" "$WORK/mkfat" "$d/k17.img" 32 kernel "$d/k17"
	if LC_ALL=C grep -aq 'K17M' "$d/k17.img"; then ok; else bad "mkfat kept over-16-MiB file contents"; fi
}

test_elf2pe() {
	local d=$WORK/t-elf2pe
	mkdir -p "$d"
	printf 'void _start(void) { for (;;) { } }\nint data_word = 7;\n' >"$d/k.c"
	local arch machine
	for arch in x86_64 aarch64 riscv64; do
		# bash 3.2 (macOS /bin/bash) has no associative arrays.
		case $arch in
		x86_64) machine=34404 ;;
		aarch64) machine=43620 ;;
		riscv64) machine=20580 ;;
		esac
		clang --target="$arch-unknown-none-elf" -ffreestanding -fno-pic -c -O2 -o "$d/k-$arch.o" "$d/k.c" || {
			bad "elf2pe: compile $arch"
			continue
		}
		ld.lld -e _start --image-base=0 -Ttext=0x1000 -o "$d/k-$arch.elf" "$d/k-$arch.o" || {
			bad "elf2pe: link $arch"
			continue
		}
		expect_ok "elf2pe converts $arch" "$WORK/elf2pe" "$d/k-$arch.elf" "$d/k-$arch.efi"
		if [[ "$(head -c 2 "$d/k-$arch.efi")" == MZ ]]; then ok; else bad "elf2pe $arch MZ"; fi
		if [[ "$(le16 "$d/k-$arch.efi" 68)" -eq $machine ]]; then ok; else bad "elf2pe $arch machine"; fi
		if [[ "$(le16 "$d/k-$arch.efi" 88)" -eq 523 ]]; then ok; else bad "elf2pe $arch PE32+ magic"; fi
		if [[ "$(le16 "$d/k-$arch.efi" 156)" -eq 10 ]]; then ok; else bad "elf2pe $arch EFI subsystem"; fi
		if [[ "$(le32 "$d/k-$arch.efi" 104)" -ne 0 ]]; then ok; else bad "elf2pe $arch entry point"; fi
	done

	# An absolute address in a riscv64 image gets a base relocation: directory
	# entry 5 names a table whose first block covers the page of the pointer.
	printf 'void _start(void) { for (;;) { } }\nint word = 7;\nint *const address = &word;\n' >"$d/p.c"
	if clang --target=riscv64-unknown-none-elf -ffreestanding -fno-pic -mcmodel=medany -c -O2 -o "$d/p.o" "$d/p.c" &&
		ld.lld -e _start --image-base=0 -Ttext=0x1000 --emit-relocs -o "$d/p.elf" "$d/p.o"; then
		expect_ok "elf2pe converts riscv64 with an absolute address" "$WORK/elf2pe" "$d/p.elf" "$d/p.efi"
		local table size
		table=$(le32 "$d/p.efi" 240)
		size=$(le32 "$d/p.efi" 244)
		if [[ "$table" -ne 0 && "$size" -ge 12 ]]; then ok; else bad "elf2pe riscv64 base relocation directory"; fi
		if LC_ALL=C grep -aq '\.reloc' "$d/p.efi"; then ok; else bad "elf2pe riscv64 .reloc section"; fi
	else
		bad "elf2pe: build riscv64 with an absolute address"
	fi
	if clang --target=x86_64-unknown-none-elf -ffreestanding -fno-pic -c -O2 -o "$d/q.o" "$d/p.c" &&
		ld.lld -e _start --image-base=0 -Ttext=0x1000 --emit-relocs -o "$d/q.elf" "$d/q.o"; then
		expect_fail "elf2pe rejects relocations kept for x86_64" "$WORK/elf2pe" "$d/q.elf" "$d/q.efi"
	else
		bad "elf2pe: build x86_64 with an absolute address"
	fi

	expect_fail "elf2pe rejects non-ELF" "$WORK/elf2pe" "$d/k.c" "$d/x.efi"
	expect_fail "elf2pe rejects empty" "$WORK/elf2pe" /dev/null "$d/x.efi"
	expect_fail "elf2pe rejects relocatable" "$WORK/elf2pe" "$d/k-x86_64.o" "$d/x.efi"
	head -c 64 "$d/k-x86_64.elf" >"$d/trunc.elf"
	expect_fail "elf2pe rejects truncated section table" "$WORK/elf2pe" "$d/trunc.elf" "$d/x.efi"
	cp "$d/k-x86_64.elf" "$d/badshoff.elf"
	printf '\xff\xff\xff\xff\xff\xff\xff\x7f' | dd of="$d/badshoff.elf" bs=1 seek=40 conv=notrunc 2>/dev/null
	expect_fail "elf2pe rejects wrapping section offset" "$WORK/elf2pe" "$d/badshoff.elf" "$d/x.efi"
	cp "$d/k-x86_64.elf" "$d/badmach.elf"
	printf '\x03\x00' | dd of="$d/badmach.elf" bs=1 seek=18 conv=notrunc 2>/dev/null
	expect_fail "elf2pe rejects unknown machine" "$WORK/elf2pe" "$d/badmach.elf" "$d/x.efi"
}

# put32 <file> <offset> <value>: overwrite a little-endian 32-bit word.
put32() {
	local v=$3
	printf '%b' "$(printf '\\x%02x\\x%02x\\x%02x\\x%02x' $((v & 255)) $((v >> 8 & 255)) $((v >> 16 & 255)) $((v >> 24 & 255)))" |
		dd of="$1" bs=1 seek="$2" conv=notrunc 2>/dev/null
}

test_mkkernel() {
	local d=$WORK/t-mkkernel base=0xffffff8000200000
	local version
	read -r version <"$ROOT/Tools/forge/deployment-version"
	local -a ld=(ld64.lld -arch x86_64 -e _start -headerpad 0x400 -platform_version macos "$version" "$version")
	mkdir -p "$d"
	printf '\t.text\n\t.globl _start\n_start:\n\thlt\n\t.data\nv:\t.quad 0\n' >"$d/k.S"
	# Comparing with an external function's address reads it from a GOT slot,
	# which the linker fills with the link address.
	printf 'extern void h(void);\n__attribute__((noinline)) int k(void (*p)(void)) { return p == h; }\nint start(void) { return k(0); }\n' >"$d/got.c"
	printf 'void h(void) {}\n' >"$d/h.c"
	if ! {
		clang --target="x86_64-graphyx-macosx$version" -c -o "$d/k.o" "$d/k.S" &&
			clang --target="x86_64-graphyx-macosx$version" -O2 -c -o "$d/got.o" "$d/got.c" &&
			clang --target="x86_64-graphyx-macosx$version" -O2 -c -o "$d/h.o" "$d/h.c" &&
			"${ld[@]}" -pagezero_size 0 -no_pie -no_fixup_chains -o "$d/good" "$d/k.o" &&
			"${ld[@]}" -pagezero_size 0 -pie -no_fixup_chains -o "$d/pie" "$d/k.o" &&
			"${ld[@]}" -pagezero_size 0 -pie -fixup_chains -o "$d/chained" "$d/k.o" &&
			"${ld[@]}" -pagezero_size 0 -no_pie -no_fixup_chains -o "$d/got" "$d/got.o" "$d/h.o" &&
			"${ld[@]}" -no_pie -no_fixup_chains -o "$d/pagezero" "$d/k.o"
	}; then
		bad "mkkernel: build the fixtures"
		return
	fi

	expect_ok "mkkernel moves a static link" "$WORK/mkkernel" "$d/good" "$d/out" "$base"
	llvm-objdump --macho --private-headers "$d/out" >"$d/headers"
	if grep -q 'vmaddr 0xffffff8000200000' "$d/headers"; then ok; else bad "mkkernel: __TEXT not at the base"; fi
	if grep -q 'cmd LC_UNIXTHREAD' "$d/headers" && grep -q 'rip  *0xffffff80002' "$d/headers"; then ok; else bad "mkkernel: no LC_UNIXTHREAD with a high rip"; fi
	if grep -qE 'cmd (LC_MAIN|LC_LOAD_DYLINKER|LC_DYLD_INFO_ONLY)$' "$d/headers"; then bad "mkkernel: dyld commands left"; else ok; fi
	if grep -q 'DYLDLINK' "$d/headers"; then bad "mkkernel: MH_DYLDLINK left set"; else ok; fi
	if llvm-nm "$d/out" | grep -q '^ffffff8000200000 A __mh_execute_header$'; then ok; else bad "mkkernel: __mh_execute_header not moved"; fi

	# arm64: ld64.lld marks the output MH_PIE and ignores -no_pie, so mkkernel
	# accepts that bit on arm64 and clears it; the entry is an
	# ARM_THREAD_STATE64 (flavor 6, 68 words) with the pc in the high half.
	printf '\t.text\n\t.globl _start\n_start:\n\tret\n' >"$d/a64.S"
	if ! clang --target="aarch64-graphyx-macosx$version" -c -o "$d/a64.o" "$d/a64.S" ||
		! ld64.lld -arch arm64 -e _start -pagezero_size 0 -headerpad 0x800 \
			-platform_version macos "$version" "$version" -no_fixup_chains \
			-o "$d/good-a64" "$d/a64.o"; then
		bad "mkkernel: build the arm64 fixture"
		return
	fi
	local a64base=0xfffffe0040200000
	expect_ok "mkkernel moves an arm64 static link" "$WORK/mkkernel" "$d/good-a64" "$d/out-a64" "$a64base"
	llvm-objdump --macho --private-headers "$d/out-a64" >"$d/headers-a64"
	if grep -q 'cmd LC_UNIXTHREAD' "$d/headers-a64"; then ok; else bad "mkkernel: no arm64 LC_UNIXTHREAD"; fi
	if grep -q 'flavor ARM_THREAD_STATE64' "$d/headers-a64" &&
		grep -q 'count ARM_THREAD_STATE64_COUNT' "$d/headers-a64"; then ok; else bad "mkkernel: arm64 thread state is not 68 words"; fi
	if grep -q ' pc 0xfffffe0040200' "$d/headers-a64"; then ok; else bad "mkkernel: the arm64 pc is not in the high half"; fi
	if grep -q 'PIE' "$d/headers-a64"; then bad "mkkernel: MH_PIE left set on the arm64 output"; else ok; fi

	# refuses <name> <message> <input> [base]: mkkernel fails, saying why.
	refuses() {
		expect_fail "mkkernel refuses $1" "$WORK/mkkernel" "$3" "$d/x" "${4:-$base}"
		if grep -q -- "$2" "$out"; then ok; else bad "mkkernel refused $1 for another reason: $(cat "$out")"; fi
	}
	refuses "a PIE" "position-independent" "$d/pie"
	# Chained fixups only come with a PIE; clear the flag to reach their check.
	put32 "$d/chained" 24 $(($(le32 "$d/chained" 24) & ~0x200000))
	refuses "chained fixups" "chained fixups" "$d/chained"
	refuses "a __got slot" "linker-filled pointers" "$d/got"
	refuses "__PAGEZERO" "__PAGEZERO" "$d/pagezero"
	head -c 64 "$d/good" >"$d/trunc"
	refuses "truncated load commands" "load commands run past the end" "$d/trunc"
	cp "$d/good" "$d/shortsym"
	cp "$d/good" "$d/locrel"
	local off=32 i cmd
	for ((i = 0; i < $(le32 "$d/good" 16); i++)); do
		cmd=$(le32 "$d/good" "$off")
		[[ $cmd -eq 2 ]] && put32 "$d/shortsym" $((off + 4)) 16
		[[ $cmd -eq 11 ]] && put32 "$d/locrel" $((off + 76)) 1
		off=$((off + $(le32 "$d/good" $((off + 4)))))
	done
	refuses "a short LC_SYMTAB" "short LC_SYMTAB" "$d/shortsym"
	refuses "local relocation entries" "relocation entries" "$d/locrel"
	refuses "an unaligned base" "page-aligned" "$d/good" 0xffffff8000200010
}

# llvm_install <dir> [<flavor>]: a stage-1 install dir in the form build.sh
# leaves it, from the test double, hashed by the checkout's hash-tools.sh.
llvm_install() {
	LLVM_DOUBLE_FLAVOR=${2:-} LLVM_DOUBLE_HASH_TOOLS="$ROOT/Tools/toolchain/llvm/hash-tools.sh" \
		bash "$ROOT/Tests/tools/llvm-build-double.sh" none "$1"
}

test_hash_tools() {
	local d=$WORK/t-hash hash="$ROOT/Tools/toolchain/llvm/hash-tools.sh" headers
	llvm_install "$d"
	# Files outside the tool list must not enter the hash: an earlier verify
	# hashed `bin/*` and could never match the recorded list.
	printf 'extra\n' >"$d/bin/clang-21"
	printf 'extra\n' >"$d/bin/llvm-objcopy"

	if bash "$hash" "$d" >"$d/a" 2>&1; then ok; else bad "hash-tools: hashed a complete install dir"; fi
	# Same output regardless of the caller's working directory: the recorded
	# file says "bin/clang", never "./bin/clang".
	if ( cd "$d" && bash "$hash" . ) >"$d/b" 2>&1; then ok; else bad "hash-tools: ran from another cwd"; fi
	if cmp -s "$d/a" "$d/b"; then ok; else bad "hash-tools: output depends on cwd"; fi
	if grep -q 'clang-21\|llvm-objcopy' "$d/a"; then bad "hash-tools: hashed a tool outside the list"; else ok; fi
	if [[ $(wc -l <"$d/a") -eq $(bash "$hash" --list | wc -l) ]]; then ok; else bad "hash-tools: line count differs from the tool list"; fi

	# clang's resource headers are part of what --verify compares: an added
	# or changed header moves their line.
	headers=$(bash "$hash" --list | grep '/$')
	if [ -n "$headers" ] && grep -q "  $headers\$" "$d/a"; then ok; else bad "hash-tools: no line for clang's resource headers"; fi
	printf '/* new */\n' >"$d/${headers}float.h"
	bash "$hash" "$d" >"$d/c" 2>&1
	printf '/* changed */\n' >>"$d/${headers}stddef.h"
	bash "$hash" "$d" >"$d/e" 2>&1
	if ! cmp -s "$d/a" "$d/c" && ! cmp -s "$d/c" "$d/e"; then ok; else bad "hash-tools: ignores clang's resource headers"; fi

	llvm_install "$WORK/t-hash-missing"
	mv "$WORK/t-hash-missing/bin/ld64.lld" "$WORK/t-hash-missing/ld64.lld.aside"
	expect_fail "hash-tools reports a missing tool" bash "$hash" "$WORK/t-hash-missing"
	llvm_install "$WORK/t-hash-noheaders"
	mv "$WORK/t-hash-noheaders/lib/clang" "$WORK/t-hash-noheaders/clang.aside"
	expect_fail "hash-tools reports missing resource headers" bash "$hash" "$WORK/t-hash-noheaders"
	expect_fail "hash-tools rejects a non-directory" bash "$hash" "$d/nope"
}

test_stage1_llvm_bin() {
	# The gates take clang and lld from a restored cache entry; an entry that is
	# incomplete or tampered with must be refused before anything is built.
	local key=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
	local good="$WORK/llvm-bin/good/$key" d check="$ROOT/Tools/ci/stage1-llvm-bin.sh"
	llvm_install "$good"
	printf 'stage1 %s\n' "$key" >"$good/.stage1-ok"

	expect_ok "stage1-llvm-bin accepts a complete entry" bash "$check" "$good"
	if [ "$(cat "$out")" = "$good/bin" ]; then ok; else bad "stage1-llvm-bin printed $(cat "$out")"; fi

	# fresh <case>: a copy of the good entry under the same key.
	fresh() {
		d="$WORK/llvm-bin/$1/$key"
		mkdir -p "${d%/*}"
		cp -a "$good" "$d"
	}
	fresh truncated
	head -n 3 "$good/tools.sha256" >"$d/tools.sha256"
	expect_fail "stage1-llvm-bin refuses a truncated tools.sha256" bash "$check" "$d"
	fresh tampered
	printf 'other\n' >"$d/bin/ld64.lld"
	expect_fail "stage1-llvm-bin refuses a changed tool" bash "$check" "$d"
	fresh header
	printf '/* changed */\n' >>"$d/$(bash "$ROOT/Tools/toolchain/llvm/hash-tools.sh" --list | grep '/$')stddef.h"
	expect_fail "stage1-llvm-bin refuses a changed resource header" bash "$check" "$d"
	fresh noexec
	chmod -x "$d/bin/clang"
	expect_fail "stage1-llvm-bin refuses a tool that cannot run" bash "$check" "$d"
	fresh stamp
	printf 'stage1 %s\n' "${key%?}0" >"$d/.stage1-ok"
	expect_fail "stage1-llvm-bin refuses another key's stamp" bash "$check" "$d"
	expect_fail "stage1-llvm-bin refuses a missing entry" bash "$check" "$WORK/llvm-bin/none/$key"

	# gates.sh checks the entry before any other gate runs.
	expect_fail "gates.sh needs the LLVM directory and the range" bash "$ROOT/Tools/ci/gates.sh" HEAD
	expect_fail "gates.sh refuses a missing LLVM entry" bash "$ROOT/Tools/ci/gates.sh" "$WORK/llvm-bin/none/$key" HEAD
	if grep -q '== Rust' "$out"; then bad "gates.sh ran other gates before checking the LLVM entry"; else ok; fi
}

test_doc_paths() {
	# GAP-32: the legacy design doc named paths that were never in the tree. The
	# live documents must keep pointing at files that exist.
	local stale live
	for stale in 'Docs/rfc/' '.mlai/DECISIONS.md' 'Tools/license-audit.py'; do
		if grep -qF -- "$stale" "$ROOT/Docs/DESIGN.md"; then bad "DESIGN.md still names $stale"; else ok; fi
	done
	for live in Docs/DECISIONS.md Tools/ci/check-spdx.sh Tools/ci/check-host-tools.sh; do
		if [ -e "$ROOT/$live" ]; then ok; else bad "DESIGN.md points at missing $live"; fi
	done
}

test_stage1_key() {
	local k1 k2 d="$WORK/keytool" t="$WORK/keycopy" key="$WORK/keycopy/Tools/toolchain/llvm/key.sh"

	k1=$(bash "$ROOT/Tools/toolchain/llvm/key.sh")
	if [[ $k1 =~ ^[0-9a-f]{64}$ ]]; then ok; else bad "stage1 key is not a sha256: $k1"; fi
	if [ "$(bash "$ROOT/Tools/toolchain/llvm/key.sh")" = "$k1" ]; then ok; else bad "stage1 key is not deterministic"; fi

	# The host tools decide what the build produces, so they are keyed: the
	# version line, and the bytes of the program, since every build of a
	# release prints the same version.
	mkdir -p "$d/a" "$d/b"
	printf '#!/bin/sh\necho "cmake version 0.0.0-under-test"\n' >"$d/a/cmake"
	printf '#!/bin/sh\n# another build\necho "cmake version 0.0.0-under-test"\n' >"$d/b/cmake"
	chmod +x "$d/a/cmake" "$d/b/cmake"
	k2=$(PATH="$d/a:$PATH" bash "$ROOT/Tools/toolchain/llvm/key.sh")
	if [ "$k1" != "$k2" ]; then ok; else bad "stage1 key ignores the host cmake version"; fi
	if [ "$(PATH="$d/b:$PATH" bash "$ROOT/Tools/toolchain/llvm/key.sh")" != "$k2" ]; then ok; else
		bad "stage1 key ignores which cmake binary runs the build"
	fi

	# GAP-55, GAP-61: the stage-1 set carries the Mach-O and TAPI tools and the
	# library that stage 2 needs.
	# The list goes into a variable first: piping printf into `grep -q` lets
	# grep exit early, and pipefail then reports the writer's SIGPIPE as a
	# failure even though the tool was found.
	local list t2 input
	list=$(bash "$ROOT/Tools/toolchain/llvm/hash-tools.sh" --list)
	for t2 in bin/llvm-objdump bin/llvm-lipo bin/dsymutil bin/llvm-readtapi bin/llvm-cov lib/libclang.so; do
		if grep -qx "$t2" <<<"$list"; then ok; else bad "hash-tools: $t2 is not in the stage-1 list"; fi
	done

	# ... and the content of the scripts that build it, and what the fetch
	# prunes from the source.
	mkdir -p "$t/Tools/ci"
	cp -a "$ROOT/Tools/toolchain" "$t/Tools/"
	cp "$ROOT/Tools/ci/vendors.sh" "$t/Tools/ci/"
	cp "$ROOT/VENDORS" "$t/"
	k1=$(bash "$key")
	if [ "$k1" = "$(bash "$ROOT/Tools/toolchain/llvm/key.sh")" ]; then ok; else bad "stage1 key depends on the checkout path"; fi
	for input in Tools/toolchain/llvm/build.sh Tools/toolchain/llvm/host-triple.cmake \
		Tools/toolchain/fetch-pruned.sh Tools/toolchain/host-tool.sh VENDORS; do
		if [ "$input" = VENDORS ]; then
			rewrite "$t/VENDORS" '"llvm/cmake/config.guess", ' ''
		else
			printf '\n# a change to a hashed input\n' >>"$t/$input"
		fi
		k2=$(bash "$key")
		if [ "$k2" != "$k1" ]; then ok; else bad "stage1 key ignores $input"; fi
		k1=$k2
	done
}

test_buildtools_key() {
	# The build tools and LLVM are separate stage-1 components: a change to one
	# must not move the other's cache key (GAP-55), or a byacc fix would cost a
	# full LLVM rebuild.
	local t="$WORK/bt-tree" bt llvm
	mkdir -p "$t/Tools/forge" "$t/Tools/ci" "$t/Boot" "$t/Manifests"
	cp -a "$ROOT/Tools/toolchain" "$ROOT/Tools/mig" "$t/Tools/"
	cp -a "$ROOT/Manifests/mig" "$t/Manifests/"
	cp "$ROOT/Tools/ci/vendors.sh" "$t/Tools/ci/"
	cp "$ROOT/Tools/forge/deployment-version" "$t/Tools/forge/"
	cp -a "$ROOT/Boot/mkfat" "$ROOT/Boot/elf2pe" "$t/Boot/"
	cp "$ROOT/VENDORS" "$t/"

	bt=$(bash "$t/Tools/toolchain/buildtools/key.sh")
	llvm=$(bash "$ROOT/Tools/toolchain/llvm/key.sh" "$t/Tools/toolchain")
	if [[ $bt =~ ^[0-9a-f]{64}$ ]]; then ok; else bad "buildtools key is not a sha256: $bt"; fi
	if [ "$bt" = "$(bash "$ROOT/Tools/toolchain/buildtools/key.sh")" ]; then ok; else bad "buildtools key depends on the checkout path"; fi

	printf '\n# a change to an LLVM input\n' >>"$t/Tools/toolchain/llvm/build.sh"
	if [ "$(bash "$t/Tools/toolchain/buildtools/key.sh")" = "$bt" ]; then ok; else bad "an LLVM change moved the buildtools key"; fi
	if [ "$(bash "$ROOT/Tools/toolchain/llvm/key.sh" "$t/Tools/toolchain")" != "$llvm" ]; then ok; else bad "llvm key ignores llvm/build.sh"; fi
	llvm=$(bash "$ROOT/Tools/toolchain/llvm/key.sh" "$t/Tools/toolchain")

	local input
	for input in Tools/toolchain/buildtools/build.sh Manifests/mig/patches/series Boot/mkfat/mkfat.c \
		Tools/forge/deployment-version VENDORS; do
		if [ "$input" = VENDORS ]; then
			rewrite "$t/VENDORS" '"t20260126"' '"t20251214"'
		else
			printf '\n' >>"$t/$input"
		fi
		if [ "$(bash "$t/Tools/toolchain/buildtools/key.sh")" != "$bt" ]; then ok; else bad "buildtools key ignores $input"; fi
		bt=$(bash "$t/Tools/toolchain/buildtools/key.sh")
		if [ "$(bash "$ROOT/Tools/toolchain/llvm/key.sh" "$t/Tools/toolchain")" = "$llvm" ]; then ok; else bad "a change to $input moved the llvm key"; fi
	done
	# Every stage-1 LLVM build says "clang version 21.1.6"; a rebuilt clang with
	# that same version line must still move the key.
	local cc="$WORK/bt-cc"
	mkdir -p "$cc/a" "$cc/b"
	for v in a b; do
		printf '#!/bin/sh\n# build %s\necho "clang version 21.1.6"\n' "$v" >"$cc/$v/clang"
		chmod +x "$cc/$v/clang"
	done
	if [ "$(PATH="$cc/a:$PATH" bash "$t/Tools/toolchain/buildtools/key.sh")" != "$(PATH="$cc/b:$PATH" bash "$t/Tools/toolchain/buildtools/key.sh")" ]; then ok; else bad "buildtools key ignores which clang binary builds them"; fi

	# Only the byacc and unifdef pins are keyed, not the rest of VENDORS.
	printf '\n# unrelated\n' >>"$t/VENDORS"
	if [ "$(bash "$t/Tools/toolchain/buildtools/key.sh")" = "$bt" ]; then ok; else bad "an unrelated VENDORS edit moved the buildtools key"; fi

	expect_ok "vendor-pin reads a fetched pin" bash "$ROOT/Tools/toolchain/buildtools/vendor-pin.sh" byacc
	if [[ $(wc -l <"$out") -eq 3 ]] && grep -qx '[0-9a-f]\{40\}' "$out"; then ok; else bad "vendor-pin output is not upstream, tag, commit"; fi
	expect_fail "vendor-pin refuses a committed tree" bash "$ROOT/Tools/toolchain/buildtools/vendor-pin.sh" xnu
	expect_fail "vendor-pin refuses an unknown name" bash "$ROOT/Tools/toolchain/buildtools/vendor-pin.sh" no-such-tree
	expect_fail "buildtools --verify refuses a cold cache" bash "$t/Tools/toolchain/buildtools.sh" --verify
	if grep -q "not built" "$out"; then ok; else bad "buildtools --verify did not say the cache is cold"; fi
	expect_fail "buildtools rejects an unknown flag" bash "$ROOT/Tools/toolchain/buildtools.sh" --fast

	# build.sh deletes nothing (AGENTS.md); it used to empty bin/, libexec/ and
	# obj/ of the directory it was given.
	mkdir -p "$WORK/bt-used/bin"
	touch "$WORK/bt-used/bin/kept"
	expect_fail "buildtools/build.sh reuses a directory that holds a file" \
		bash "$ROOT/Tools/toolchain/buildtools/build.sh" "$WORK/bt-used" "$WORK/bt-used-obj"
	if [ -e "$WORK/bt-used/bin/kept" ] && grep -q 'is not empty' "$out"; then ok; else
		bad "buildtools/build.sh did not refuse a used directory: $(cat "$out")"
	fi
}

test_buildtools_verify() {
	# A verify that cannot fail proves nothing: tamper with the recorded hashes
	# and with an installed tool, and expect both checks to refuse.
	local t="$WORK/bt-verify" bin
	mkdir -p "$t/Tools/forge" "$t/Tools/ci" "$t/Boot" "$t/Manifests" "$t/build/vendor" "$t/Kernel/xnu/SETUP"
	cp -a "$ROOT/Tools/toolchain" "$ROOT/Tools/mig" "$t/Tools/"
	cp -a "$ROOT/Manifests/mig" "$t/Manifests/"
	cp "$ROOT/Tools/ci/vendors.sh" "$ROOT/Tools/ci/licence-policy.sh" "$ROOT/Tools/ci/licence-policy.txt" "$t/Tools/ci/"
	cp "$ROOT/Tools/forge/deployment-version" "$t/Tools/forge/"
	cp -a "$ROOT/Boot/mkfat" "$ROOT/Boot/elf2pe" "$t/Boot/"
	cp -a "$ROOT/Kernel/xnu/SETUP/config" "$t/Kernel/xnu/SETUP/"
	cp "$ROOT/VENDORS" "$t/"

	# A cache entry without a complete build is refused, not emptied: it used
	# to be removed with everything in it.
	bin=$(bash "$t/Tools/toolchain/buildtools.sh" --print-bin)
	mkdir -p "$bin"
	touch "$bin/partial"
	expect_fail "buildtools replaces an incomplete cache entry" bash "$t/Tools/toolchain/buildtools.sh"
	if [ -e "$bin/partial" ] && grep -q 'holds no complete build' "$out"; then ok; else
		bad "buildtools did not refuse an incomplete cache entry: $(cat "$out")"
	fi
	mv "$(dirname "$bin")" "$(dirname "$bin").aside"

	expect_ok "buildtools builds in a scratch tree" bash "$t/Tools/toolchain/buildtools.sh"
	expect_ok "buildtools --verify passes on an honest cache" bash "$t/Tools/toolchain/buildtools.sh" --verify

	# Two runs race for one key: a complete entry appears just before this run
	# moves its build into place. The loser takes the winner's build.
	local cache shim="$WORK/bt-race-shim"
	cache=$(dirname "$bin")
	cp -a "$cache" "$WORK/bt-race-won"
	mv "$cache" "$WORK/bt-race-first"
	mkdir -p "$shim"
	cat >"$shim/mv" <<'SHIM'
#!/bin/bash
if [ "$1" = -T ] && [ "$3" = "$RACE_CACHE" ] && [ ! -e "$3" ]; then
	cp -a "$RACE_WON" "$3"
fi
exec "$REAL_MV" "$@"
SHIM
	chmod +x "$shim/mv"
	expect_ok "buildtools takes a complete entry another run installed first" \
		env PATH="$shim:$PATH" REAL_MV="$(command -v mv)" RACE_CACHE="$cache" \
		RACE_WON="$WORK/bt-race-won" bash "$t/Tools/toolchain/buildtools.sh"
	if grep -q 'another run installed' "$out"; then ok; else
		bad "buildtools did not say another run won: $(cat "$out")"
	fi

	cp "$bin/../tools.sha256" "$WORK/tools.sha256.good"
	{
		IFS= read -r first
		printf 'deadbeef%s\n' "${first:8}"
		cat
	} <"$bin/../tools.sha256" >"$WORK/tools.sha256.tampered"
	cp "$WORK/tools.sha256.tampered" "$bin/../tools.sha256"
	if cmp -s "$bin/../tools.sha256" "$WORK/tools.sha256.good"; then bad "the tamper left tools.sha256 unchanged"; else ok; fi
	expect_fail "buildtools --verify refuses a tampered tools.sha256" bash "$t/Tools/toolchain/buildtools.sh" --verify
	cp "$WORK/tools.sha256.good" "$bin/../tools.sha256"

	printf '\n' >>"$bin/unifdef"
	expect_fail "buildtools refuses a tampered installed tool" bash "$t/Tools/toolchain/buildtools.sh"
	if grep -q "do not match tools.sha256" "$out"; then ok; else bad "buildtools did not name the hash mismatch"; fi
	expect_fail "buildtools --verify refuses a tampered installed tool" bash "$t/Tools/toolchain/buildtools.sh" --verify

	touch "$t/build/vendor/byacc/stray.h"
	expect_fail "fetch refuses a pinned tree with an untracked file" bash "$t/Tools/toolchain/buildtools/fetch.sh" byacc
}

# llvm_upstream: a local stand-in for llvm/llvm-project, made once. Tag
# llvmorg-21.1.6 holds a GPL config.guess, which the stage-1 fetch prunes;
# llvmorg-21.1.7 adds a document in LGPL text, which nothing prunes.
llvm_upstream() {
	local up="$WORK/llvm-upstream"
	if [ ! -d "$up" ]; then
		mkdir -p "$up/llvm/cmake" "$up/clang" "$up/lld"
		git -C "$up" init -q
		git -C "$up" config uploadpack.allowFilter true
		printf 'cmake_minimum_required(VERSION 3.20)\n' >"$up/llvm/CMakeLists.txt"
		printf '# GNU General Public License\n' >"$up/llvm/cmake/config.guess"
		printf 'function(get_host_triple var)\nendfunction()\n' >"$up/llvm/cmake/GetHostTriple.cmake"
		printf 'clang\n' >"$up/clang/README"
		printf 'lld\n' >"$up/lld/README"
		git -C "$up" add -A
		git -C "$up" -c user.name=t -c user.email=t@t commit -q -m one
		git -C "$up" -c user.name=t -c user.email=t@t tag -a -m v llvmorg-21.1.6
		mkdir -p "$up/llvm/docs"
		printf 'Uses a library under the GNU Lesser General Public License.\n' >"$up/llvm/docs/Lib.rst"
		git -C "$up" add -A
		git -C "$up" -c user.name=t -c user.email=t@t commit -q -m two
		git -C "$up" -c user.name=t -c user.email=t@t tag -a -m v llvmorg-21.1.7
	fi
	printf '%s\n' "$up"
}

# stage1_tree <name> [<tag>]: a scratch tree holding the stage-1 scripts, the
# VENDORS reader and licence policy, with llvm-project pinned to the local
# upstream at <tag> (llvmorg-21.1.6 by default) and the test double in place
# of llvm/build.sh.
stage1_tree() {
	local t="$WORK/s1-$1" tag=${2:-llvmorg-21.1.6} up commit
	up=$(llvm_upstream)
	commit=$(git -C "$up" rev-parse "$tag^{commit}")
	mkdir -p "$t/Tools/ci"
	cp -a "$ROOT/Tools/toolchain" "$t/Tools/"
	cp "$ROOT/Tools/ci/vendors.sh" "$ROOT/Tools/ci/licence-policy.sh" "$ROOT/Tools/ci/licence-policy.txt" "$t/Tools/ci/"
	cp "$ROOT/Tests/tools/llvm-build-double.sh" "$t/Tools/toolchain/llvm/build.sh"
	printf '[[vendor]]\nname     = "llvm-project"\npath     = "build/vendor/llvm-project"\nupstream = "file://%s"\ntag      = "%s"\ncommit   = "%s"\nlicense  = "Apache-2.0 WITH LLVM-exception"\nprune    = ["llvm/cmake/config.guess"]\nfetch    = true\n' \
		"$up" "$tag" "$commit" >"$t/VENDORS"
	local pin="$t/Tools/toolchain/llvm/_PROVENANCE" line
	while IFS= read -r line; do
		case $line in
		'* Upstream URL: '*) line="* Upstream URL: file://$up" ;;
		'* Tag: '*) line="* Tag: $tag" ;;
		'* Commit: '*) line="* Commit: $commit" ;;
		esac
		printf '%s\n' "$line"
	done <"$ROOT/Tools/toolchain/llvm/_PROVENANCE" >"$pin"
	printf '%s\n' "$t"
}

test_llvm_fetch() {
	# Tools/toolchain/llvm/fetch.sh applies the llvm-project prune list and
	# refuses a checkout that differs from the pin by anything else; it used to
	# keep config.guess, which cmake runs, and to check tracked files only.
	local t fetch src aside
	t=$(stage1_tree fetch)
	fetch=$t/Tools/toolchain/llvm/fetch.sh
	src=$t/build/vendor/llvm-project
	expect_ok "llvm fetch takes the pinned tag" bash "$fetch"
	if [ -f "$src/llvm/CMakeLists.txt" ] && [ ! -e "$src/llvm/cmake/config.guess" ]; then ok; else
		bad "llvm fetch kept a pruned path or dropped another: $(cat "$out")"
	fi
	if git -C "$src" rev-list --objects --missing=print HEAD | grep -x "?$(git -C "$src" rev-parse HEAD:llvm/cmake/config.guess)" >/dev/null; then ok; else
		bad "llvm fetch downloaded the pruned config.guess"
	fi
	expect_ok "llvm fetch takes its own pruned checkout" bash "$fetch"
	printf '# GNU General Public License\n' >"$src/llvm/cmake/config.guess"
	expect_fail "llvm fetch refuses a checkout that holds a pruned path" bash "$fetch"
	if grep -q 'pruned path llvm/cmake/config.guess is present' "$out" && [ -f "$src/llvm/cmake/config.guess" ]; then ok; else
		bad "llvm fetch did not refuse, and keep, a checkout holding a pruned path: $(cat "$out")"
	fi

	# --refetch replaces that checkout without deleting it.
	expect_ok "llvm fetch --refetch replaces a checkout that holds a pruned path" bash "$fetch" --refetch
	aside=$(ls -d "$t"/build/vendor-runs/llvm-project.*/replaced 2>/dev/null) || true
	if [ -f "$aside/llvm/cmake/config.guess" ] && [ ! -e "$src/llvm/cmake/config.guess" ]; then ok; else
		bad "llvm fetch --refetch did not set the old checkout aside: $(cat "$out")"
	fi
	touch "$src/clang/stray.h"
	expect_fail "llvm fetch refuses a pinned tree with an untracked file" bash "$fetch"

	t=$(stage1_tree fetch-tag)
	rewrite "$t/Tools/toolchain/llvm/_PROVENANCE" "* Tag: llvmorg-21.1.6" "* Tag: llvmorg-21.1.7"
	expect_fail "llvm fetch refuses a tag that names another commit" bash "$t/Tools/toolchain/llvm/fetch.sh"

	# GNU-family text that the prune list does not name stops the fetch.
	t=$(stage1_tree fetch-lgpl llvmorg-21.1.7)
	expect_fail "llvm fetch refuses a tree with LGPL text" bash "$t/Tools/toolchain/llvm/fetch.sh"
	if grep -q 'llvm/docs/Lib.rst: licence text names LGPL' "$out"; then ok; else bad "llvm fetch did not name the LGPL file: $(cat "$out")"; fi
}

test_stage1_driver() {
	# stage1.sh builds in a run directory and moves the finished entry into
	# the cache; it used to build straight into the entry, over whatever an
	# earlier run had left there, and to delete its verify rebuild.
	local t s1 entry runs
	t=$(stage1_tree driver)
	s1=$t/Tools/toolchain/stage1.sh
	expect_fail "stage1 --verify refuses a cold cache" bash "$s1" --verify
	if grep -q 'not built' "$out"; then ok; else bad "stage1 --verify did not say the cache is cold: $(cat "$out")"; fi
	expect_ok "stage1 builds a cold entry" bash "$s1"
	entry=$t/build/toolchain/$(bash "$t/Tools/toolchain/llvm/key.sh")
	if [ -f "$entry/.stage1-ok" ] && [ -f "$entry/tools.sha256" ]; then ok; else bad "stage1 left no complete entry: $(cat "$out")"; fi
	expect_ok "stage1 --verify passes an honest entry" bash "$s1" --verify

	expect_fail "stage1 --verify refuses a rebuild that differs" env LLVM_DOUBLE_FLAVOR=other bash "$s1" --verify
	runs=$(grep -l 'other' "$t"/build/toolchain/stage1-runs/verify-*/install/bin/clang 2>/dev/null) || true
	if grep -q 'differs from the recorded' "$out" && [ -n "$runs" ]; then ok; else
		bad "stage1 --verify did not keep the rebuild that differed: $(cat "$out")"
	fi

	printf '/* changed */\n' >>"$entry/$(bash "$t/Tools/toolchain/llvm/hash-tools.sh" --list | grep '/$')stddef.h"
	expect_fail "stage1 refuses an entry whose resource headers changed" bash "$s1"

	# A build that stopped before its stamp leaves an entry that is refused
	# and kept, never built over.
	t=$(stage1_tree nostamp)
	s1=$t/Tools/toolchain/stage1.sh
	entry=$t/build/toolchain/$(bash "$t/Tools/toolchain/llvm/key.sh")
	bash "$t/Tools/toolchain/llvm/build.sh" none "$entry"
	cp "$entry/tools.sha256" "$WORK/s1-nostamp.sha256"
	expect_fail "stage1 builds over an entry with no stamp" env LLVM_DOUBLE_FLAVOR=other bash "$s1"
	if grep -q 'holds no complete build' "$out" && [ ! -e "$entry/.stage1-ok" ] &&
		cmp -s "$entry/tools.sha256" "$WORK/s1-nostamp.sha256"; then ok; else
		bad "stage1 did not refuse and keep an entry with no stamp: $(cat "$out")"
	fi
	expect_fail "stage1 --verify refuses an entry with no stamp" bash "$s1" --verify

	# Two runs race for one key: a complete entry appears just before this
	# run moves its build into place. The loser takes the winner's build.
	t=$(stage1_tree race)
	s1=$t/Tools/toolchain/stage1.sh
	entry=$t/build/toolchain/$(bash "$t/Tools/toolchain/llvm/key.sh")
	local won="$WORK/s1-race-won" shim="$WORK/s1-race-shim"
	bash "$t/Tools/toolchain/llvm/build.sh" none "$won"
	printf 'stage1 %s\n' "${entry##*/}" >"$won/.stage1-ok"
	mkdir -p "$shim"
	cat >"$shim/mv" <<'SHIM'
#!/bin/bash
if [ "$1" = -T ] && [ "$3" = "$RACE_CACHE" ] && [ ! -e "$3" ]; then
	cp -a "$RACE_WON" "$3"
fi
exec "$REAL_MV" "$@"
SHIM
	chmod +x "$shim/mv"
	expect_ok "stage1 takes a complete entry another run installed first" \
		env PATH="$shim:$PATH" REAL_MV="$(command -v mv)" RACE_CACHE="$entry" RACE_WON="$won" bash "$s1"
	if grep -q 'another run installed' "$out"; then ok; else bad "stage1 did not say another run won: $(cat "$out")"; fi
}

test_mig_deployment() {
	# Manifests/mig/build.sh writes Tools/forge/deployment-version into the mig it
	# installs. A target line in patch 03 that names its own version, or a file
	# that holds no version, stops it before anything compiles; byacc is `true`,
	# so a clean tree goes on to fail later, at the compile.
	local t="$WORK/mig-deploy" port03
	mkdir -p "$t/Tools/forge" "$t/Manifests"
	cp -a "$ROOT/Tools/mig" "$t/Tools/"
	cp -a "$ROOT/Manifests/mig" "$t/Manifests/"
	cp "$ROOT/Tools/forge/deployment-version" "$t/Tools/forge/"
	port03=$t/Manifests/mig/patches/03-mig-sh-linux-port.patch
	mig_build() { BYACC=true PATCHSERIES="$WORK/patchseries" bash "$t/Manifests/mig/build.sh" --out "$t/out-$1"; }

	next_out
	mig_build clean >"$out" 2>&1
	if ! grep -q 'deployment' "$out"; then ok; else bad "mig build refused a clean deployment version: $(cat "$out")"; fi

	rewrite "$port03" 'macosx@DEPLOYMENT_VERSION@"' 'macosx26.5"'
	expect_fail "mig build takes a hard-coded target version" mig_build hardcoded
	if grep -q 'without @DEPLOYMENT_VERSION@' "$out"; then ok; else bad "mig build did not name the hard-coded target: $(cat "$out")"; fi
	cp "$ROOT/Manifests/mig/patches/03-mig-sh-linux-port.patch" "$port03"

	printf '26.5&x\n' >"$t/Tools/forge/deployment-version"
	expect_fail "mig build takes a deployment version that is not one" mig_build bad-version
	if grep -q 'not a version' "$out"; then ok; else bad "mig build did not reject '26.5&x': $(cat "$out")"; fi
}

test_mig_out() {
	# Manifests/mig/build.sh deletes nothing (AGENTS.md): it used to empty <out>/work
	# before each build and to write into Tools/mig without --out.
	local t="$WORK/mig-out"
	mkdir -p "$t/Tools/forge" "$t/Manifests" "$t/out/work"
	cp -a "$ROOT/Tools/mig" "$t/Tools/"
	cp -a "$ROOT/Manifests/mig" "$t/Manifests/"
	cp "$ROOT/Tools/forge/deployment-version" "$t/Tools/forge/"
	touch "$t/out/work/kept"
	expect_fail "mig build reuses a work directory that holds a file" \
		env BYACC=true PATCHSERIES="$WORK/patchseries" bash "$t/Manifests/mig/build.sh" --out "$t/out"
	if [ -e "$t/out/work/kept" ] && grep -q 'is not empty' "$out"; then ok; else
		bad "mig build did not refuse a work directory that holds a file: $(cat "$out")"
	fi
	expect_fail "mig build runs without --out" \
		env BYACC=true PATCHSERIES="$WORK/patchseries" bash "$t/Manifests/mig/build.sh"
	if grep -q '^usage:' "$out" && [ ! -e "$t/Tools/mig/work" ] && [ ! -e "$t/Manifests/mig/work" ]; then ok; else
		bad "mig build without --out did not stop at its usage: $(cat "$out")"
	fi
}

test_fetch_pin() {
	# Tools/toolchain/fetch-pruned.sh, through buildtools/fetch.sh: a pruned
	# file is never downloaded, not even into .git (the owner's rule, ADR-41),
	# a checkout that differs from the pin is refused and never edited, and
	# GNU text the prune list misses stops the fetch. It used to fetch every
	# blob and git rm the pruned ones, in a new fetch and in place.
	local up="$WORK/upstream" t="$WORK/fetch-tree" first second third gpl fetch dest aside
	git init -q "$up"
	git -C "$up" config uploadpack.allowFilter true
	git -C "$up" -c user.name=t -c user.email=t@t commit -q --allow-empty -m one
	first=$(git -C "$up" rev-parse HEAD)
	printf 'int main(void) { return 0; }\n' >"$up/main.c"
	printf '# GNU General Public License\n' >"$up/config.guess"
	git -C "$up" add main.c config.guess
	git -C "$up" -c user.name=t -c user.email=t@t commit -q -m two
	second=$(git -C "$up" rev-parse HEAD)
	gpl=$(git -C "$up" rev-parse HEAD:config.guess)
	git -C "$up" -c user.name=t -c user.email=t@t tag -a -m v v1 "$second"
	# Debian's copyright format names a licence by its short name, on a line
	# of its own: byacc's package/debian/copyright did so for config.guess.
	printf 'Files: config.guess\nLicense: GPL-3\n' >"$up/copyright"
	git -C "$up" add copyright
	git -C "$up" -c user.name=t -c user.email=t@t commit -q -m three
	third=$(git -C "$up" rev-parse HEAD)
	git -C "$up" -c user.name=t -c user.email=t@t tag -a -m v v2 "$third"

	mkdir -p "$t/Tools/toolchain" "$t/Tools/ci"
	cp -a "$ROOT/Tools/toolchain/buildtools" "$ROOT/Tools/toolchain/fetch-pruned.sh" "$t/Tools/toolchain/"
	cp "$ROOT/Tools/ci/vendors.sh" "$ROOT/Tools/ci/licence-policy.sh" "$ROOT/Tools/ci/licence-policy.txt" "$t/Tools/ci/"
	printf '[[vendor]]\nname     = "demo"\npath     = "build/vendor/demo"\nupstream = "file://%s"\ntag      = "v1"\ncommit   = "%s"\nlicense  = "MIT"\nprune    = ["config.guess"]\nfetch    = true\n' \
		"$up" "$first" >"$t/VENDORS"
	fetch=$t/Tools/toolchain/buildtools/fetch.sh
	dest=$t/build/vendor/demo
	expect_fail "fetch refuses a tag that names another commit" bash "$fetch" demo
	if grep -q "$first" "$out"; then ok; else bad "fetch did not report the pin mismatch: $(cat "$out")"; fi

	rewrite "$t/VENDORS" "$first" "$second"
	expect_ok "fetch takes a tag that names the pinned commit" bash "$fetch" demo
	if [ "$(git -C "$dest" rev-parse HEAD)" = "$second" ] &&
		[ "$(git -C "$dest" rev-parse 'HEAD^{tree}')" = "$(git -C "$up" rev-parse "$second^{tree}")" ]; then ok; else
		bad "fetch checked out another commit or tree"
	fi
	if [ -f "$dest/main.c" ] && [ ! -e "$dest/config.guess" ]; then ok; else
		bad "fetch kept a pruned path or dropped another"
	fi
	# The tree names the pruned blob; the object store must not hold it, and
	# nothing may fetch it later.
	if git -C "$dest" cat-file --batch-all-objects --batch-check='%(objectname)' | grep -x "$gpl" >/dev/null; then
		bad "fetch downloaded the pruned blob $gpl"
	else ok; fi
	if git -C "$dest" rev-list --objects --missing=print HEAD | grep -x "?$gpl" >/dev/null; then ok; else
		bad "the pinned tree does not name the pruned blob as missing"
	fi
	expect_fail "a pruned blob cannot be fetched into the checkout later" git -C "$dest" cat-file -p HEAD:config.guess
	expect_ok "fetch takes its own pruned checkout" bash "$fetch" demo

	# A checkout that holds a pruned path again is refused and left as it is.
	printf '# GNU General Public License\n' >"$dest/config.guess"
	expect_fail "fetch refuses a checkout that holds a pruned path" bash "$fetch" demo
	if grep -q 'pruned path config.guess is present' "$out" && [ -f "$dest/config.guess" ]; then ok; else
		bad "fetch did not refuse, and keep, a checkout holding a pruned path: $(cat "$out")"
	fi
	expect_ok "fetch --refetch replaces a checkout that holds a pruned path" bash "$fetch" demo --refetch
	aside=$(ls -d "$t"/build/vendor-runs/demo.*/replaced 2>/dev/null) || true
	if [ -f "$aside/config.guess" ] && [ ! -e "$dest/config.guess" ] && [ -f "$dest/main.c" ]; then ok; else
		bad "fetch --refetch did not set the old checkout aside: $(cat "$out")"
	fi

	# A server that ignores the blob filter sends the pruned blob along.
	git -C "$up" config uploadpack.allowFilter false
	expect_fail "fetch refuses a download that holds the pruned blob" bash "$fetch" demo --refetch
	if grep -q 'not exactly the pruned blobs' "$out"; then ok; else bad "fetch did not name the downloaded blob: $(cat "$out")"; fi
	git -C "$up" config uploadpack.allowFilter true

	rewrite "$t/VENDORS" "$second" "$third"
	rewrite "$t/VENDORS" '"v1"' '"v2"'
	expect_fail "fetch refuses GNU licence text the prune list misses" bash "$fetch" demo --refetch
	if grep -q 'copyright: licence text names GPL' "$out"; then ok; else bad "fetch did not name the GPL short name: $(cat "$out")"; fi

	# A pin may name a branch. New commits on top of the pinned one must not stop
	# the fetch, which still takes the pinned commit; a branch rewritten without
	# it must. cctools-port's branch moved twice in 2026-12, and each time every
	# gate run stopped until the pin followed.
	git -C "$up" branch line "$third"
	rewrite "$t/VENDORS" "$third" "$second"
	rewrite "$t/VENDORS" '"v2"' '"line"'
	expect_ok "fetch takes a pin its branch has moved past" bash "$fetch" demo --refetch
	if [ "$(git -C "$dest" rev-parse HEAD)" = "$second" ]; then ok; else bad "fetch followed the branch instead of the pin"; fi
	git -C "$up" config uploadpack.allowFilter false
	expect_fail "fetch refuses a branch history that brings files" bash "$fetch" demo --refetch
	if grep -q 'sent more than the commits' "$out"; then ok; else bad "fetch did not name the unfiltered history: $(cat "$out")"; fi
	git -C "$up" config uploadpack.allowFilter true
	git -C "$up" branch -f line "$first"
	expect_fail "fetch refuses a branch that no longer holds the pin" bash "$fetch" demo --refetch
	if grep -q 'does not hold the pin' "$out"; then ok; else bad "fetch did not name the lost pin: $(cat "$out")"; fi
}

test_commit_subjects() {
	# GAP-59: subjects stay short and lowercase-scoped. The checker reads the
	# repository it lives in, so run a copy inside a scratch repository.
	local d="$WORK/commitrepo"
	mkdir -p "$d/Tools/ci"
	cp "$ROOT/Tools/ci/check-commit-subjects.sh" "$ROOT/Tools/ci/commit-owner" "$d/Tools/ci/"
	git -C "$d" init -q
	# SYSTEM-DESIGN.md 2.7: the gate takes only the owner's identity.
	local owner email
	read -r owner <"$ROOT/Tools/ci/commit-owner"
	email=${owner##*<}
	git -C "$d" config user.email "${email%>}"
	git -C "$d" config user.name "${owner% <*}"
	printf 'a\n' >"$d/a"
	git -C "$d" add a
	git -C "$d" commit -qm "forge: a good subject"

	if bash "$d/Tools/ci/check-commit-subjects.sh" 'HEAD^..HEAD' >/dev/null 2>&1; then ok; else bad "commit-subjects rejects a good subject"; fi

	printf 'b\n' >"$d/b"
	git -C "$d" add b
	git -C "$d" commit -qm "Docs: mixed case prefix"
	expect_fail "commit-subjects rejects an uppercase scope" bash "$d/Tools/ci/check-commit-subjects.sh" 'HEAD^..HEAD'

	printf 'c\n' >"$d/c"
	git -C "$d" add c
	git -C "$d" commit -qm "forge: $(printf 'x%.0s' $(seq 1 80))"
	expect_fail "commit-subjects rejects an over-long subject" bash "$d/Tools/ci/check-commit-subjects.sh" 'HEAD^..HEAD'

	# ADR-32: commits at or before the accepted-history baseline are skipped,
	# so a whole-history range does not fail on decisions already taken.
	local baseline
	baseline=$(git -C "$d" rev-parse HEAD)
	if COMMIT_RULE_BASELINE=$baseline bash "$d/Tools/ci/check-commit-subjects.sh" HEAD >/dev/null 2>&1; then ok; else bad "commit-subjects ignores the accepted-history baseline"; fi

	git -C "$d" -c user.name=other -c user.email=other@example.invalid commit -q --allow-empty -m "forge: another author"
	expect_fail "commit-subjects rejects an author who is not the owner" bash "$d/Tools/ci/check-commit-subjects.sh" 'HEAD^..HEAD'
}

test_expect_probe() {
	# BUG-26: a test kernel that panics for a real reason must fail the smoke.
	local d="$WORK/probe" check="$ROOT/Boot/expect-probe.sh"
	mkdir -p "$d"
	probe_log_good() {
		printf 'TESTKERNEL boot\r\nTESTKERNEL cmdline\r\nTESTKERNEL dt-ok nodes=0x00000006 props=0x00000017\r\n'
		printf 'TESTKERNEL handoff-ok\r\nPANIC BEGIN magic=0x504e4943 rev=1\r\n'
		printf 'PSTR probe-reached\r\nFRAME 0x200344\r\nPANIC END\r\n'
	}
	probe_log_good >"$d/good"
	expect_ok "expect-probe accepts a CRLF log" bash "$check" "$d/good" t
	tr -d '\r' <"$d/good" >"$d/lf"
	expect_ok "expect-probe accepts an LF log" bash "$check" "$d/lf" t
	{ printf 'BdsDxe: starting\r\n\033[0m\033[2J'; probe_log_good; } >"$d/esc"
	expect_ok "expect-probe accepts firmware escapes before the kernel" bash "$check" "$d/esc" t

	cp "$d/good" "$d/reason"
	rewrite "$d/reason" probe-reached bootargs-version-bad
	expect_fail "expect-probe rejects another panic reason" bash "$check" "$d/reason" t
	grep -v handoff-ok "$d/good" >"$d/nohandoff"
	expect_fail "expect-probe rejects a log without the hand-off" bash "$check" "$d/nohandoff" t
	{ probe_log_good; probe_log_good | tail -n 4; } >"$d/twice"
	expect_fail "expect-probe rejects two panics" bash "$check" "$d/twice" t
	grep -v 'PANIC END' "$d/good" >"$d/truncated"
	expect_fail "expect-probe rejects a truncated panic block" bash "$check" "$d/truncated" t
	tac "$d/good" >"$d/reversed"
	expect_fail "expect-probe rejects the lines out of order" bash "$check" "$d/reversed" t
	cp "$d/good" "$d/suffix"
	rewrite "$d/suffix" 'PSTR probe-reached' 'PSTR probe-reached-not'
	expect_fail "expect-probe rejects a reason with a suffix" bash "$check" "$d/suffix" t
	: >"$d/empty"
	expect_fail "expect-probe rejects an empty log" bash "$check" "$d/empty" t
	expect_fail "expect-probe rejects a missing log" bash "$check" "$d/none" t
	expect_fail "expect-probe needs two arguments" bash "$check" "$d/good"
}

test_probe_runner() {
	# Tests/probes/run.sh runs only on a Mac, so run a copy against stand-ins for
	# the macOS commands: an Apple silicon machine whose bash runs under Rosetta.
	# Its results file is committed, so a build failure must not leave the
	# checkout's absolute path (which holds the user name) in it.
	local d="$WORK/probe-runner"
	local tree="$d/tree" fake="$d/fake"
	mkdir -p "$fake" "$tree/Tests/probes/fake/ok" "$tree/Tests/probes/fake/bad" "$d/vol"
	cp "$ROOT/Tests/probes/run.sh" "$tree/Tests/probes/run.sh"
	# The good probe prints its work directory and $HOME, both absolute paths under
	# the scratch tree, so the results file shows whether they were replaced.
	cat >"$tree/Tests/probes/fake/ok/main.c" <<-'EOF'
		#include <stdio.h>
		#include <stdlib.h>
		int main(int argc, char **argv) {
		    printf("where %s %s\n", argc > 1 ? argv[1] : "", getenv("HOME"));
		    return 0;
		}
	EOF
	printf 'int main(void) { return }\n' >"$tree/Tests/probes/fake/bad/main.c"

	cat >"$fake/uname" <<-'EOF'
		#!/bin/bash
		case "$1" in -s) echo Darwin ;; -m) echo x86_64 ;; *) echo Darwin 25.0.0 test x86_64 ;; esac
	EOF
	cat >"$fake/id" <<-'EOF'
		#!/bin/bash
		echo 501
	EOF
	cat >"$fake/sysctl" <<-'EOF'
		#!/bin/bash
		case "$2" in
		hw.optional.arm64 | sysctl.proc_translated) echo 1 ;;
		hw.model) echo Mac99,1 ;;
		*) exit 1 ;;
		esac
	EOF
	cat >"$fake/sw_vers" <<-'EOF'
		#!/bin/bash
		case "$1" in -buildVersion) echo 27C00 ;; *) echo test ;; esac
	EOF
	cat >"$fake/arch" <<-'EOF'
		#!/bin/bash
		shift
		exec "$@"
	EOF
	# xcrun clang -arch <a> ...: the host clang, without the Darwin-only -arch.
	cat >"$fake/xcrun" <<-'EOF'
		#!/bin/bash
		case "$1" in --find) exit 0 ;; --show-*) echo test; exit 0 ;; esac
		shift
		args=()
		while [ "$#" -gt 0 ]; do
			if [ "$1" = -arch ]; then shift 2; continue; fi
			args+=("$1")
			shift
		done
		exec clang -fuse-ld=lld "${args[@]}"
	EOF
	chmod +x "$fake"/*

	mkdir -p "$d/home"
	HOME="$d/home" PATH="$fake:$PATH" bash "$tree/Tests/probes/run.sh" --out "$d/one" >"$d/log-one" 2>&1
	HOME="$d/home" PATH="$fake:$PATH" bash "$tree/Tests/probes/run.sh" --out "$d/two" --workdir "$d/vol" >"$d/log-two" 2>&1
	# A relative --out from another directory: the runner compiles from the
	# checkout, so the path must be resolved against the caller's directory.
	(cd "$d" && HOME="$d/home" PATH="$fake:$PATH" bash "$tree/Tests/probes/run.sh" --out rel fake/ok >"$d/log-rel" 2>&1)
	local one two rel
	one=$(find "$d/one" -maxdepth 1 -name '*.txt')
	two=$(find "$d/two" -maxdepth 1 -name '*.txt')
	rel=$(find "$d/rel" -maxdepth 1 -name '*.txt' 2>/dev/null)
	if [ -f "$one" ] && [ -f "$two" ] && [ -f "$rel" ]; then ok; else
		bad "probe runner: no results file ($(cat "$d/log-one" "$d/log-rel"))"
		return
	fi
	# The label, the probe's output and its exit status, in that order.
	if grep -A2 -x '== probe fake/ok arch=arm64 translated=0' "$one" | grep -qx '== exit 0'; then ok; else bad "probe runner: native arm64 run missing or not run"; fi
	if grep -A2 -x '== probe fake/ok arch=x86_64 translated=1' "$one" | grep -qx '== exit 0'; then ok; else bad "probe runner: translated x86_64 run missing or not run"; fi
	if grep -A2 -x '== probe fake/ok arch=arm64 translated=0' "$rel" | grep -qx '== exit 0'; then ok; else bad "probe runner: a relative --out broke the build"; fi
	if grep -qx 'where <out>/work/fake-ok-arm64 <home>' "$one"; then ok; else bad "probe runner: probe output paths not replaced"; fi
	if grep -qx 'runner.translated: 1' "$one"; then ok; else bad "probe runner: its own translation is not recorded"; fi
	if grep -qx 'build-failed' "$one"; then ok; else bad "probe runner: the broken probe did not fail to build"; fi
	if grep -qF "$d" "$one"; then bad "probe runner: results file names an absolute path"; else ok; fi
	if [ "$(basename "$one")" != "$(basename "$two")" ]; then ok; else bad "probe runner: two runs share the name $(basename "$one")"; fi
	expect_fail "probe runner refuses a missing --workdir" env PATH="$fake:$PATH" bash "$tree/Tests/probes/run.sh" --out "$d/three" --workdir "$d/none"
	if [ -e "$d/three" ]; then bad "probe runner: a refused --workdir left $d/three"; else ok; fi
}

test_patchseries
test_mkfat
test_elf2pe
test_mkkernel
test_hash_tools
test_stage1_llvm_bin
test_doc_paths
test_stage1_key
test_buildtools_key
test_buildtools_verify
test_llvm_fetch
test_stage1_driver
test_mig_deployment
test_mig_out
test_fetch_pin
test_commit_subjects
test_expect_probe
test_probe_runner

if bash "$ROOT/Tests/gates/planted.sh"; then ok "planted gate tests"; else bad "planted gate tests"; fi

echo "host tool scratch directory: $WORK"
echo "host tool tests: $passed passed, $failed failed"
[[ $failed -eq 0 ]]
