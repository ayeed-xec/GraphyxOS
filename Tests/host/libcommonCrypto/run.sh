#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The whole published CommonCrypto, with the patch series the library is built
# with, on Kernel/libcc_kext as libcorecrypto.dylib has it: see test.toml.
#
# A lane whose tool is missing prints PARTIAL SKIP, and LIBCC_REQUIRE_TOOLCHAIN=1
# makes that a failure.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcommonCrypto.XXXXXX")}
mkdir -p "$dir"
dir=$(cd "$dir" && pwd)

if [ "$(uname -s)" != Linux ]; then
	echo "libcommonCrypto: SKIP: the shims stand in for macOS on Linux only"
	exit 77
fi
# shellcheck source=Tests/host/libcommonCrypto/library.sh
. "$root/Tests/host/libcommonCrypto/library.sh"

# build <folder> <compiler and flags>: the library and the checks over it.
build()
{
	local out="$dir/$1" flags
	shift
	flags=("$@" "${common[@]}" -DCC_USERSPACE=1 -I"$library/include" "${shims[@]}")
	objects "$out/ours" "${ours[@]}"
	theirs_for "$@"
	objects "$out/theirs" "${theirs[@]}"
	"$@" "${interface_flags[@]}" -DCC_USERSPACE=1 -o "$out/interface" "$suite/interface.c" "$suite/entropy.c" \
		"$out"/ours/*.o "$out"/theirs/*.o "${interface_link[@]}"
	"$@" "${interface_flags[@]}" -o "$out/fuzz" "$suite/fuzz.c" "$suite/entropy.c" \
		"$out"/ours/*.o "$out"/theirs/*.o "${fuzz_link[@]}"
}

# programs <folder> <compiler and flags>: Apple's programs over the same library.
programs()
{
	local out="$dir/$1" flags
	shift
	flags=("$@" "${common[@]}" -w "${paths[@]}" -I"$programs/util" -I"$programs/test"
		-include programs.h)
	objects "$out/tests" "${tests[@]}"
	# One of them checks that the headers serve C++. Nothing of it needs watching.
	flags=("$(command -v clang++ || echo clang)" -O1 "${common[@]:1}" -w -fno-exceptions -I"$suite/shim/cxx"
		"${paths[@]}" -I"$programs/util" -I"$programs/test")
	objects "$out/tests" "$programs/CommonCrypto/CommonCPP.cpp"
	"$@" "${common[@]}" -Wall -Wextra "${paths[@]}" -I"$programs/util" -I"$programs/test" \
		-o "$out/regression" "$suite/regression.c" \
		"$out"/ours/*.o "$out"/theirs/*.o "$out"/tests/*.o -lpthread -lm
}

# sanitizes <flag>: sets $sanitizer to a compiler that links with it. In CI
# "clang" may be gcc, which has no MSan.
sanitizer=''
sanitizes()
{
	for sanitizer in clang clang-18; do
		printf 'int main(void) { return 0; }\n' |
			"$sanitizer" "$1" -x c - -o "$dir/probe" 2>/dev/null && return
	done
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcommonCrypto: no compiler links with $1, and one is required here" >&2
		exit 1
	fi
	echo "libcommonCrypto: PARTIAL SKIP: no compiler links with $1"
	return 1
}

# start <name> <command>: in the background, with its output in <name>.log.
running=()
start()
{
	local name=$1
	shift
	"$@" >"$dir/$name.log" 2>&1 &
	running+=("$name:$!")
}

mkdir -p "$dir/plain/mach-o"
build plain clang -O2

# The probe of request R16 over our library has to print what it printed on a Mac.
# Its own header refuses to be built elsewhere, and gives it only these three.
clang "${common[@]}" "${paths[@]}" -DPROBE_H -include stdio.h -include stdlib.h -include string.h \
	-o "$dir/plain/modes" "$root/Tests/probes/commoncrypto/modes/main.c" \
	"$dir"/plain/ours/*.o "$dir"/plain/theirs/*.o -lpthread
for accel in 0 1; do
	if ! CC_NO_ACCEL=$accel "$dir/plain/modes" | diff <(grep -v '^#' "$suite/modes-macos-26.3.txt") - >&2; then
		echo "libcommonCrypto: modes differ from macOS 26.3 (CC_NO_ACCEL=$accel)" >&2
		exit 1
	fi
done
echo "modes: $(grep -vc '^#' "$suite/modes-macos-26.3.txt") answers, as macOS 26.3 gave them"

# R50 the same, of its lines the ones that every run repeats. A DH secret or a private
# exponent is a byte shorter in one key of 256. What it asks for R51 has no answer yet.
repeated()
{
	local line
	while IFS= read -r line; do
		case $line in
		dh-public\ * | dh-edge\ * | ec-components\ * | number-random\ * | no-answer\ *) continue ;;
		rsa-lengths\ * | rsa-modulus\ * | rsa-size\ * | rsa-from-data\ modulus=*) continue ;;
		rsa-containers\ export=private\ *) continue ;;
		checksum\ *\ key=8\ *) ;;
		checksum\ *) continue ;;
		dh-peer\ peer=2\ *\ size=19[01]) line=${line%size=*}size=192 ;;
		rsa-from-data\ sizes\ n=128\ d=12[67]\ *) line=${line/ d=12[67] / d=128 } ;;
		esac
		printf '%s\n' "$line"
	done
}
printf '%s\n' '#include <stdint.h>' \
	'static inline int32_t NSVersionOfRunTimeLibrary(const char *name)' \
	'{ (void)name; return (int32_t)0xffff0000; }' >"$dir/plain/mach-o/dyld.h"
printf '%s\n' '#include <stdio.h>' '#include <stdlib.h>' '#include <string.h>' '#include <unistd.h>' \
	'#define probe_enter(count, values) ((void)(count), (void)(values))' \
	'#define must(good, what) ((good) ? (void)0 : (perror(what), exit(1)))' >"$dir/plain/publickey.h"
clang "${common[@]}" "${paths[@]}" -I"$dir/plain" -DPROBE_H -include "$dir/plain/publickey.h" \
	-o "$dir/plain/publickey" "$root/Tests/probes/commoncrypto/publickey/main.c" \
	"$dir"/plain/ours/*.o "$dir"/plain/theirs/*.o -lpthread
for accel in 0 1; do
	CC_NO_ACCEL=$accel "$dir/plain/publickey" >"$dir/publickey-$accel.log"
	if ! repeated <"$dir/publickey-$accel.log" |
		diff <(grep -v '^#' "$suite/publickey-macos-26.3.txt") - >&2; then
		echo "libcommonCrypto: public keys differ from macOS 26.3 (CC_NO_ACCEL=$accel)" >&2
		exit 1
	fi
done
echo "publickey: $(grep -vc '^#' "$suite/publickey-macos-26.3.txt") answers, as macOS 26.3 gave them"

programs plain clang -O2
start regression "$dir/plain/regression"
start interface "$dir/plain/interface"
start interface-portable env CC_NO_ACCEL=1 "$dir/plain/interface"
if sanitizes -fsanitize=address,undefined; then
	# shellcheck disable=SC2054 # the comma is the flag's
	address=("$sanitizer" -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined)
	build address "${address[@]}"
	# CommonCryptoSymGCM.c has arrays of no length and testbyteBuffer.c compares
	# nothing at NULL; and no program frees all it asks for.
	programs address "${address[@]}" -fno-sanitize=vla-bound,nonnull-attribute
	start interface-address "$dir/address/interface"
	start fuzz-address "$dir/address/fuzz" "${FUZZ_ROUNDS:-20000}" "${FUZZ_SEED:-1}"
	start regression-address env ASAN_OPTIONS=detect_leaks=0 "$dir/address/regression"
fi
if sanitizes -fsanitize=memory; then
	build memory "$sanitizer" -g -O1 -fsanitize=memory -fno-sanitize-recover=memory
	start interface-memory "$dir/memory/interface"
	start fuzz-memory "$dir/memory/fuzz" "${FUZZ_ROUNDS:-20000}" "${FUZZ_SEED:-2}"
fi

status=0
count() { grep -aoE "^$1: [0-9]+ passed, 0 failed" "$dir/$2.log" | grep -oE '[0-9]+' | head -1; }
regression='' interface=''
for one in "${running[@]}"; do
	name=${one%%:*}
	kind=${name%%-*}
	if ! wait "${one#*:}"; then
		echo "libcommonCrypto: $name failed" >&2
		grep -aE '^interface|^fuzz|^not ok|ERROR|WARNING|runtime error|error:|^ +#[0-9] ' "$dir/$name.log" |
			head -40 >&2
		status=1
		continue
	fi
	if [ "$kind" = fuzz ]; then
		echo "$name: $(tail -n 1 "$dir/$name.log")"
		continue
	fi
	now=$(count "$kind" "$name")
	echo "$name: ${now:-no} passed"
	# Every lane has to run the same checks.
	if [ -z "${!kind}" ]; then
		printf -v "$kind" '%s' "$now"
	elif [ "${!kind}" != "$now" ]; then
		echo "libcommonCrypto: $name ran $now checks, not ${!kind}" >&2
		status=1
	fi
done
[ "$status" = 0 ] || exit "$status"
echo "libcommonCrypto: regression $regression passed, interface $interface passed, 0 failed in every lane"
