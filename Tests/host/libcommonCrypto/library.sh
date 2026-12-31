# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash disable=SC2034,SC2154,SC2054
# (what is set here is for the script that sources it, and the other way round)
#
# The published CommonCrypto with its patch series, ready to compile on a Linux
# host. Sourced with $root and $dir set, never run:
#
#   . "$root/Tests/host/libcommonCrypto/library.sh"
#   flags=(clang -O2 "${their_flags[@]}")
#   objects "$dir/theirs" "${theirs[@]}"

library="$root/Kernel/libcc_kext"
crypto="$root/Libraries/libcommonCrypto"
patches="$root/Manifests/libcommonCrypto/patches"
suite="$root/Tests/host/libcommonCrypto"
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

# The patched sources, as forge makes them.
"${host_cc:-clang}" -std=gnu11 -O1 -o "$dir/patchseries" "$root/Manifests/mig/patchseries.c"
mkdir -p "$dir/src"
cp -R "$crypto/lib" "$crypto/libcn" "$dir/src/"
chmod -R u+w "$dir/src"
while IFS= read -r patch; do
	case $patch in '' | '#'*) continue ;; esac
	(cd "$dir/src" && "$dir/patchseries" -p1 "$patches/$patch")
done <"$patches/series"
programs="$dir/src/CCRegression"
cp -R "$crypto/CCRegression" "$programs"
chmod -R u+w "$programs"
(cd "$programs" && "$dir/patchseries" -p1 "$suite/no-twin-diversification.patch")

# <CommonCrypto/...> as an SDK has it: public and private headers in one place.
mkdir -p "$dir/include/CommonCrypto" "$dir/include/CommonNumerics"
for header in "$crypto"/include/*.h "$crypto"/include/Private/*.h; do
	for place in CommonCrypto CommonNumerics; do
		link="$dir/include/$place/$(basename "$header")"
		[ -e "$link" ] || ln -s "$header" "$link"
	done
done

ours=()
while IFS= read -r line; do ours+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
# CommonCollabKeyGen.c is what the library leaves out.
theirs=()
while IFS= read -r line; do theirs+=("$line"); done < <(
	find "$dir/src/lib" "$dir/src/libcn" -name '*.c' ! -name CommonCollabKeyGen.c | sort
)
theirs+=("$suite/host.c")
tests=()
while IFS= read -r line; do tests+=("$line"); done < <(
	find "$programs/CommonCrypto" "$programs/CommonNumerics" "$programs/util" -name '*.c' \
		! -name CommonCollabKeyGen.c | sort
)
tests+=("$programs/test/testmore.c")

shims=(-I"$suite/shim" -I"$root/Tests/host/libcc_kext_symmetric/shim"
	-I"$root/Tests/host/libcc_kext_user_rng/include" -I"$root/Libraries/CarbonHeaders")
paths=(-I"$library/include" -I"$dir/src/lib" -I"$dir/src/libcn" -I"$dir/include"
	-I"$crypto/include/Private" "${shims[@]}")
common=(-std=gnu11 -D_GNU_SOURCE '-D__unused=__attribute__((unused))')
# Ours is held to its own warnings elsewhere; theirs to errors here.
# gen_std_crc_table.c shifts a signed 1 into the sign bit, and the table of modes
# has one function for each kind that is not there (theirs_for). Three of their files
# call memcpy() with no header for it, as Manifests/libcommonCrypto builds them.
their_flags=("${common[@]}" -include string.h -w -fno-sanitize=shift-base -Werror=implicit-function-declaration
	-Werror=incompatible-pointer-types -Werror=int-conversion -Werror=vla "${paths[@]}")
interface_flags=("${common[@]}" -Wall -Wextra -Wno-deprecated-declarations "${paths[@]}")
interface_link=(-Wl,--wrap=malloc,--wrap=free,--wrap=ccrng,--wrap=getentropy -lpthread)
fuzz_link=(-Wl,--wrap=getentropy -lpthread)

# theirs_for <compiler and flags>: sets $flags for their files. Only clang has UBSan's
# "function" check, and gcc refuses the name.
theirs_for()
{
	flags=("$@" "${their_flags[@]}")
	if "$1" -fno-sanitize=function -fsyntax-only -x c /dev/null 2>/dev/null; then
		flags+=(-fno-sanitize=function)
	fi
}

# objects <folder> <flags in $flags> <source>...: one object a source, a few at a time.
objects()
{
	local out=$1 source pids=() pid status=0
	shift
	mkdir -p "$out"
	for source in "$@"; do
		"${flags[@]}" -c "$source" -o "$out/$(basename "$(dirname "$source")")_$(basename "$source").o" &
		pids+=("$!")
		if [ "${#pids[@]}" -ge "$jobs" ]; then
			wait "${pids[0]}" || status=1
			pids=("${pids[@]:1}")
		fi
	done
	for pid in ${pids[@]+"${pids[@]}"}; do
		wait "$pid" || status=1
	done
	return "$status"
}
