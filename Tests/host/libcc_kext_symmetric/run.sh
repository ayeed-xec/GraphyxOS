#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# CommonCrypto's symmetric ciphers on Kernel/libcc_kext: see test.toml. The
# vendored files are compiled where they are, with no patch and, by clang, with
# every warning an error; gcc does not read `* __unused name` as they mean it.
#
# A lane whose tool is missing prints PARTIAL SKIP, and LIBCC_REQUIRE_TOOLCHAIN=1
# makes that a failure for the sanitizers.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_symmetric.XXXXXX")}
mkdir -p "$dir"

library="$root/Kernel/libcc_kext"
crypto="$root/Libraries/libcommonCrypto"
programs="$crypto/CCRegression"
suite="$root/Tests/host/libcc_kext_symmetric"
units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)

# <CommonCrypto/...> as an SDK has it: public and private headers in one place.
mkdir -p "$dir/include/CommonCrypto" "$dir/include/CommonNumerics"
for header in "$crypto"/include/*.h "$crypto"/include/Private/*.h; do
	for place in CommonCrypto CommonNumerics; do
		link="$dir/include/$place/$(basename "$header")"
		[ -e "$link" ] || ln -s "$header" "$link"
	done
done

paths=(-I"$library/include" -I"$crypto/lib" -I"$crypto/libcn" -I"$dir/include"
	-I"$crypto/include/Private" -I"$suite/shim")
unused='-D__unused=__attribute__((unused))'
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

# build <folder> <compiler> [flags]: bridge and regression in <folder>.
build()
{
	local out="$dir/$1" cc=$2 strict=(-Wall -Wextra -Werror) unit
	shift 2
	mkdir -p "$out"
	# Asked of the preprocessor: a CI job has gcc on PATH under the name clang.
	"$cc" -dM -E -x c /dev/null | grep __clang__ >/dev/null || strict=()

	# shellcheck disable=SC2016 # the inner shell expands them
	for unit in "${units[@]}"; do
		printf '%s\0%s\0' "$unit" "$out/lib_$(printf '%s' "${unit#"$library/src/"}" | tr / _).o"
	done | COMPILE="$cc" FLAGS="$*" INCLUDE="$library/include" xargs -0 -n 2 -P "$jobs" \
		sh -c '$COMPILE -std=gnu11 -Wall -Wextra -Werror $FLAGS -I"$INCLUDE" -c "$1" -o "$2"' _

	# The bridge puts one noMode() cast to each accessor's type in the empty places
	# of its table, which clang's UBSan reports when it is called.
	case "${strict[*]-} $* " in
	*Werror*undefined*) set -- "$@" -fno-sanitize=function ;;
	esac
	"$cc" -std=gnu11 ${strict[@]+"${strict[@]}"} "$@" "${paths[@]}" "$unused" \
		-c "$crypto/lib/corecryptoSymmetricBridge.c" -o "$out/bridge_vendored.o"
	"$cc" -std=gnu11 -Wall "$@" "${paths[@]}" "$unused" -Wno-unknown-pragmas \
		-o "$out/bridge" "$suite/bridge.c" "$out/bridge_vendored.o" "$out"/lib_*.o

	# CommonCryptor.c does arithmetic on void pointers and the programs are
	# written for macOS, so only errors count here. The programs themselves
	# declare an array of length 0, pass NULL to memcpy() for no bytes and read
	# pointers they never set: the first two are switched off for these files
	# (the library's objects keep them), and MSan goes without the programs.
	case " $* " in
	*memory*) return ;;
	*undefined*) set -- "$@" -fno-sanitize=vla-bound,nonnull-attribute ;;
	esac
	"$cc" -std=gnu11 -w "$@" -D_GNU_SOURCE "${paths[@]}" "$unused" \
		-I"$programs/util" -I"$programs/test" -include test_host.h \
		-o "$out/regression" "$suite/regression.c" \
		"$crypto/lib/CommonCryptor.c" "$crypto/lib/CommonCryptorGCM.c" \
		"$programs"/CommonCrypto/{CCCryptorTestFuncs,CommonCryptorWithData}.c \
		"$programs"/CommonCrypto/CommonCryptoSym{ECB,CBC,OFB,CFB,CTR,GCM,CCM,XTS,RC2}.c \
		"$programs"/CommonCrypto/CommonCryptoSym{Regression,Offset,ZeroLength}.c \
		"$programs"/CommonCrypto/CommonCrypto{OutputLength,NoPad,CTSPadding,Reset,Blowfish}.c \
		"$programs"/test/testmore.c "$programs"/util/{testbyteBuffer,testutil}.c \
		"$out/bridge_vendored.o" "$out"/lib_*.o
}

# lane <what> <folder> [runner]: both programs, in the background.
lanes=()
folders=()
pids=()
lane()
{
	local out="$dir/$2" log="$dir/lane${#lanes[@]}"
	lanes+=("$1")
	folders+=("$out")
	shift 2
	(
		set -e
		"$@" "$out/bridge" >"$log.bridge" 2>&1
		[ ! -x "$out/regression" ] || "$@" "$out/regression" >"$log.regression" 2>&1
	) &
	pids+=("$!")
}

skip()
{
	echo "libcc_kext_symmetric: PARTIAL SKIP $1" >&2
	[ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" != 1 ] || exit 1
}

# first <flag> <compiler>...: the first compiler that links with the flag.
first()
{
	local flag=$1 compiler
	shift
	for compiler in "$@"; do
		if command -v "$compiler" >/dev/null 2>&1 &&
			printf 'int main(void) { return 0; }\n' |
			"$compiler" -x c "$flag" -o "$dir/probe" - >/dev/null 2>&1; then
			echo "$compiler"
			return
		fi
	done
}

asan=$(first -fsanitize=address,undefined clang clang-18)
msan=$(first -fsanitize=memory clang clang-18)
cross=""
if [ "$(uname -m)" = x86_64 ]; then
	cross=$(first -static "${CC_AARCH64:-aarch64-linux-gnu-gcc}")
	qemu=${QEMU_AARCH64:-qemu-aarch64}
	# Not plain max: QEMU 8.2.10 with 2048-bit SVE gives wrong AES from the portable
	# code, at some addresses only. Nothing here uses SVE.
	qemu_cpu=max,sve=off,sme=off
	command -v "$qemu" >/dev/null 2>&1 || cross=""
	[ -n "$cross" ] || skip "arm64: no cross compiler or qemu"
fi
[ -n "$asan" ] || skip "ASan and UBSan: no compiler with their runtime"
[ -n "$msan" ] || skip "MSan: no clang with its runtime"

build plain clang -O2
lane "accelerated" plain env
lane "CC_NO_ACCEL=1" plain env CC_NO_ACCEL=1
for feature in aes clmul vaes vpclmul avx2 pmull; do
	lane "CC_CPU_DISABLE=$feature" plain env CC_CPU_DISABLE=$feature
done
# The published programs free little of what they allocate, so no leak check.
if [ -n "$asan" ]; then
	build asan "$asan" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
	lane "ASan and UBSan" asan env ASAN_OPTIONS=detect_leaks=0
	lane "ASan and UBSan, CC_NO_ACCEL=1" asan env CC_NO_ACCEL=1 ASAN_OPTIONS=detect_leaks=0
fi
# The crypto instructions carry no MSan shadow, so the portable paths only.
if [ -n "$msan" ]; then
	build msan "$msan" -O1 -g -fsanitize=memory
	lane "MSan, CC_NO_ACCEL=1" msan env CC_NO_ACCEL=1
fi
if [ -n "$cross" ]; then
	build arm64 "$cross" -O2 -static
	lane "arm64 under qemu" arm64 "$qemu" -cpu "$qemu_cpu"
	lane "arm64 under qemu, CC_NO_ACCEL=1" arm64 env CC_NO_ACCEL=1 "$qemu" -cpu "$qemu_cpu"
fi

# count <log> <pattern>: the number in the line that says all passed, or nothing.
count()
{
	local line
	[ -f "$1" ] || return 0
	while IFS= read -r line; do
		if [[ $line =~ $2 ]]; then
			echo "${BASH_REMATCH[1]}"
			return
		fi
	done <"$1"
}

# Every lane has to end well, and to have made the same number of checks.
bridge=""
regression=""
failed=0
for i in "${!lanes[@]}"; do
	log="$dir/lane$i"
	status=0
	wait "${pids[$i]}" || status=$?
	b=$(count "$log.bridge" '^commoncrypto bridge: ([0-9]+) passed, 0 failed$')
	r=not-run
	[ ! -x "${folders[$i]}/regression" ] ||
		r=$(count "$log.regression" \
			'^commoncrypto regression: ([0-9]+) passed, 0 failed, 0 programs')
	bridge=${bridge:-$b}
	regression=${regression:-$r}
	echo "${lanes[$i]}: bridge ${b:-failed}, regression ${r:-failed}"
	if [ "$status" != 0 ] || [ -z "$b" ] || [ "$b" != "$bridge" ] || [ -z "$r" ] ||
		{ [ "$r" != not-run ] && [ "$r" != "$regression" ]; }; then
		tail -n 20 "$log.bridge" >&2 || true
		grep -asE 'error:|failed|ERROR|WARNING' "$log.regression" | tail -n 20 >&2 || true
		failed=1
	fi
done
[ "$failed" = 0 ] || exit 1

echo "libcc_kext_symmetric: bridge $bridge passed, regression $regression passed, 0 failed"
