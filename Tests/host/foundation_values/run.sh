#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
source_dir=$root/Frameworks/Foundation/src
userland=$root/Tests/images/userland

if [ "$(uname -s)" != Darwin ]; then
	echo "foundation_values: needs a Mac" >&2
	exit 2
fi
what=${1:-compare}
[ $# -eq 0 ] || shift
[ $# -gt 0 ] || set -- "$(uname -m)"

mkdir -p "$root/.scratch/foundation_values"
out=$(mktemp -d "$root/.scratch/foundation_values/run.XXXXXX")
echo "output in $out"

export OBJC_DISABLE_INITIALIZE_FORK_SAFETY=YES
export ASAN_OPTIONS=handle_segv=0:handle_sigbus=0:handle_abort=0:detect_leaks=0:allocator_may_return_null=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export TSAN_OPTIONS=halt_on_error=1

compiler=$(xcrun --find clang)
SDKROOT=$(xcrun --show-sdk-path)
export SDKROOT
failed=0

inputs() {
	case $1 in
	checks) files=("$here/checks.m" "$userland"/foundation-{uuid,decimal,transform}.m) ;;
	random | threads | speed | memory) files=("$here/$1.m") ;;
	*) files=("$root/Tests/probes/foundation/$1/main.m") ;;
	esac
	arc=-fno-objc-arc
	case ${files[0]} in */main.m) arc=-fobjc-arc ;; esac
}

build_ours() {
	local arch=$1 dir=$2 name
	shift 2
	mkdir -p "$dir"
	ours=(-arch "$arch" -include "$here/ours.h" -I "$here/include" -fno-modules -g "$@")
	for name in Allocation NSUUID NSAffineTransform NSDecimal NSDecimalNumber; do
		"$compiler" "${ours[@]}" -Os -Wall -Wextra -Werror -Wno-objc-designated-initializers \
			-c "$source_dir/$name.m" -o "$dir/$name.o"
	done
	"$compiler" "${ours[@]}" -Os -DTEST_SUPPORT -Wno-objc-protocol-method-implementation \
		-c "$here/support.m" -o "$dir/support.o"
	"$compiler" -arch "$arch" -std=gnu11 -Os -g "$@" -c "$source_dir/Decimal.c" -o "$dir/Decimal.o"
}

link_ours() {
	inputs "$2"
	"$compiler" "${ours[@]}" -O1 -w "$arc" -framework Foundation "${files[@]}" "$1"/*.o -o "$1/$2"
}

link_apple() {
	inputs "$3"
	mkdir -p "$2"
	"$compiler" -arch "$1" -O1 -w "$arc" -framework Foundation "${files[@]}" -o "$2/$3"
}

run_one() {
	local dir=$1 name=$2 text line status=0
	mkdir -p "$dir/work"
	case $name in
	random) set -- "${ROUNDS:-20000}" "${SEED:-1}" ;;
	checks | threads | speed | memory) set -- ;;
	*) set -- "$dir/work" ;;
	esac
	"$dir/$name" "$@" </dev/null >"$dir/$name.raw" 2>&1 || status=$?
	while IFS= read -r line || [ -n "$line" ]; do
		case $line in method\ *) continue ;; esac
		text=${line//Our/}
		text=${text//ourDecimalValue/decimalValue}
		text=${text//ourTransformStruct/transformStruct}
		printf '%s\n' "$text"
	done <"$dir/$name.raw" >"$dir/$name.txt"
	printf 'exit %s\n' "$status" >>"$dir/$name.txt"
}

allowed() {
	local name cpu program pattern
	while read -r name cpu program pattern; do
		case $name in '' | '#'*) continue ;; esac
		[ "$program" = "$2" ] || continue
		[ "$cpu" = any ] || [ "$cpu" = "$1" ] || continue
		[[ $3 =~ $pattern ]] || continue
		printf '%s' "$name"
		return
	done <"$here/exceptions.txt"
	return 1
}

compare() {
	local arch=$1 apple=$2 mine=$3 name=$4 a b why lines=0 wrong=0 named=''
	while true; do
		a='' b=''
		IFS= read -r a <&3 || [ -n "$a" ] || a='<end>'
		IFS= read -r b <&4 || [ -n "$b" ] || b='<end>'
		[ "$a" != '<end>' ] || [ "$b" != '<end>' ] || break
		lines=$((lines + 1))
		[ "$a" != "$b" ] || continue
		if why=$(allowed "$arch" "$name" "$a | $b"); then
			named="$named$why "
			continue
		fi
		wrong=$((wrong + 1))
		[ "$wrong" -gt 5 ] || printf '  macOS: %s\n  ours:  %s\n' "$a" "$b"
	done 3<"$apple/$name.txt" 4<"$mine/$name.txt"
	printf '%s: %s lines, %s different without a name' "$name" "$lines" "$wrong"
	for why in underflow trap arm64-conversion unused-words register-bits wide-zero class-layout archiving copy-in-harness; do
		a=${named//$why /}
		b=$(((${#named} - ${#a}) / (${#why} + 1)))
		[ "$b" -eq 0 ] || printf ', %s %s' "$why" "$b"
	done
	printf '\n'
	[ "$wrong" -eq 0 ] || failed=1
}

failures() {
	local line why
	while IFS= read -r line; do
		case $line in *failed:* | *runtime\ error* | *ERROR:\ AddressSanitizer*) ;; *) continue ;; esac
		if why=$(allowed "$1" "$2" "$line"); then
			echo "$why: ${line%%: failed:*}"
		else
			echo "WITHOUT A NAME: $line"
			failed=1
		fi
	done <"$3"
}

programs="uuid decimal decimal-number affine-transform random"
for arch in "$@"; do
	apple=$out/$arch-apple
	if [ "$what" = speed ]; then
		build_ours "$arch" "$out/$arch-ours"
		link_ours "$out/$arch-ours" speed
		link_apple "$arch" "$apple" speed
		run_one "$apple" speed
		run_one "$out/$arch-ours" speed
		printf '%-30s %10s %10s %7s\n' "$arch" "macOS ns" "ours ns" ratio
		while read -r name before <&3 && read -r name after <&4; do
			[ "$name" != exit ] || continue
			ratio=$((after * 100 / (before > 0 ? before : 1)))
			printf '%-30s %7d.%02d %7d.%02d %4d.%02d\n' "$name" $((before / 1000)) \
				$((before % 1000 / 10)) $((after / 1000)) $((after % 1000 / 10)) \
				$((ratio / 100)) $((ratio % 100))
		done 3<"$apple/speed.txt" 4<"$out/$arch-ours/speed.txt"
		continue
	fi
	for name in $programs checks threads; do
		link_apple "$arch" "$apple" "$name"
		run_one "$apple" "$name"
	done
	for kind in plain sanitized; do
		mine=$out/$arch-$kind
		if [ "$kind" = plain ]; then
			build_ours "$arch" "$mine"
		else
			build_ours "$arch" "$mine" -fsanitize=address,undefined -fno-sanitize-recover=all
		fi
		echo "== $arch $kind"
		for name in $programs threads; do
			link_ours "$mine" "$name"
			run_one "$mine" "$name"
			compare "$arch" "$apple" "$mine" "$name"
		done
		link_ours "$mine" checks
		run_one "$mine" checks
		grep -qx 'exit 0' "$mine/checks.txt" || failed=1
		link_ours "$mine" memory
		run_one "$mine" memory
		grep 'memory:\|: failed' "$mine/memory.txt" || true
		if ! grep -qx 'exit 0' "$mine/memory.txt"; then
			echo "memory: FAILED, see $mine/memory.txt"
			failed=1
		fi
		failures "$arch" harness "$mine/checks.txt"
	done
	echo "== $arch image checks that macOS fails"
	failures "$arch" checks "$apple/checks.txt"
	echo "== $arch threads under TSan"
	mine=$out/$arch-threads
	build_ours "$arch" "$mine" -fsanitize=thread
	link_ours "$mine" threads
	run_one "$mine" threads
	compare "$arch" "$apple" "$mine" threads
done
[ "$what" = speed ] || echo "foundation_values: $([ "$failed" -eq 0 ] && echo no difference without a name || echo FAILED)"
exit "$failed"
