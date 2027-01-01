#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Measures candidates for another optimisation level (ADR-763): the sources of a
# component are compiled with the code-generation flags forge ships them with
# (`forge flags`), once for each level of Tools/forge/optimize-levels, and a bench
# of what the component is for is run against each build. It decides nothing and
# is no test: it prints the numbers a decision quotes.
#
#   FORGE=<forge> run.sh [zlib|string|apfs|compositor]...     (all without a name)
#
# One line a figure, tab-separated: candidate, architecture, level, row, value,
# unit. Lower is better in every row.
#
#   x86_64  the host runs the bench; the median of RUNS (5) processes counts.
#   arm64   built for aarch64-linux and run by qemu-aarch64, which counts the
#           instructions of the timed work. Only the benches of this directory
#           can take their setup off that count: apfs is counted as a whole
#           process and the compositor has sizes alone. Left out, with a line on
#           stderr, without qemu-aarch64 or a cross C library.
#   size    .text and read-only data of the component's objects, in bytes.
#
# These are ELF builds for Linux with the flags of the Mach-O ones: the same
# compiler and flags, another container, and not the system's own headers. Each
# run works in a new directory (AGENTS.md).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/host/optimize_levels
base=${BUILD_DIR:-$root/.scratch}/optimize-levels
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX")
runs=${RUNS:-5}
clang=${CLANG:-clang}
[ -n "${FORGE:-}" ] || {
	echo "optimize_levels: FORGE is not set" >&2
	exit 1
}

levels=()
declare -A level_flag=()
while read -r name flag; do
	levels+=("$name")
	level_flag[$name]=$flag
done <"$root/Tools/forge/optimize-levels"

cross=0
if command -v qemu-aarch64 >/dev/null 2>&1 &&
	echo 'int main(void){return 0;}' |
	"$clang" --target=aarch64-linux-gnu -static -fuse-ld=lld -x c - -o "$work/probe" 2>/dev/null; then
	cross=1
else
	echo "optimize_levels: no qemu-aarch64 or no aarch64-linux C library; arm64 is left out" >&2
fi

# shipped <component> <arch> <level>: the flags forge compiles the component
# with for that architecture, with the level in place of its own.
shipped() {
	local line word words out=()
	line=$(BUILD_DIR=$work/forge "$FORGE" --root "$root" flags -t "$2-graphyx" "$1" 2>"$work/forge.log" |
		grep -F " * " | head -n 1)
	[ -n "$line" ] || {
		echo "optimize_levels: forge flags has nothing for $1 on $2" >&2
		exit 1
	}
	read -r -a words <<<"$(cut -d' ' -f4- <<<"$line")"
	for word in "${words[@]}"; do
		case $word in
		-O*) out+=("${level_flag[$3]}") ;;
		*) out+=("$word") ;;
		esac
	done
	echo "${out[*]}"
}

# compiler <arch>: the compile command for it.
compiler() {
	case $1 in
	x86_64) echo "$clang" ;;
	arm64) echo "$clang --target=aarch64-linux-gnu" ;;
	esac
}

# build <dir> <arch> <flags> <extra> <bench source> <units...>: the component's
# units with <flags> and <extra> (headers and macros), the bench with -O2, one
# program at <dir>/bench; prints the size of the component's objects.
build() {
	local dir=$1 arch=$2 flags=$3 extra=$4 bench=$5 unit compile link=() text total=0
	shift 5
	compile=$(compiler "$arch")
	[ "$arch" = x86_64 ] || link=(-static -fuse-ld=lld)
	mkdir -p "$dir/objects"
	for unit in "$@"; do
		# shellcheck disable=SC2086 # words of a command line
		$compile -std=gnu11 -w $flags $extra -c "$unit" -o "$dir/objects/$(basename "$unit").o"
	done
	# shellcheck disable=SC2086
	$compile -std=gnu11 -O2 -w $extra -I"$here" "${link[@]}" -o "$dir/bench" "$bench" "$dir"/objects/*.o
	while read -r text _; do
		[[ $text =~ ^[0-9]+$ ]] && total=$((total + text))
	done < <(llvm-size "$dir"/objects/*.o)
	echo "$total"
}

row() {
	printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$@"
}

# median: the middle one of the numbers on stdin.
median() {
	local all=()
	mapfile -t all < <(sort -g)
	[ "${#all[@]}" -eq 0 ] || echo "${all[$(((${#all[@]} - 1) / 2))]}"
}

# field <pattern>: for each line of stdin that the bash pattern matches, what
# its first group caught.
field() {
	local line
	while IFS= read -r line; do
		[[ $line =~ $1 ]] && echo "${BASH_REMATCH[1]}"
	done
	return 0
}

# timed <program> <args...>: the median "ns" over $runs processes.
timed() {
	for _ in $(seq "$runs"); do "$@" | field '^ns ([0-9]+) '; done | median
}

# counted <program> <args...>: the instructions qemu-aarch64 ran for the process.
counted() {
	qemu-aarch64 -one-insn-per-tb -d exec,nochain -D /dev/stdout "$@" | grep -c '^Trace' || true
}

# own <candidate> <component> <extra> <bench source> <x86 size> <x86 reps>
#     <arm size> <modes> -- <units...>: a candidate whose bench is of this
# directory and takes "<mode> <bytes> <repetitions>".
own() {
	local name=$1 component=$2 extra=$3 bench=$4 size=$5 reps=$6 small=$7 modes=$8 level arch dir flags mode
	shift 9
	for level in "${levels[@]}"; do
		for arch in x86_64 arm64; do
			[ "$arch" = x86_64 ] || [ "$cross" = 1 ] || continue
			dir=$work/$name-$arch-$level
			flags=$(shipped "$component" "$arch" "$level")
			row "$name" "$arch" "$level" size "$(build "$dir" "$arch" "$flags" "$extra" "$bench" "$@")" bytes
			for mode in $modes; do
				if [ "$arch" = x86_64 ]; then
					row "$name" "$arch" "$level" "$mode" "$(timed "$dir/bench" "$mode" "$size" "$reps")" ns
				else
					row "$name" "$arch" "$level" "$mode" \
						$(($(counted "$dir/bench" "$mode" "$small" 1) - $(counted "$dir/bench" none "$small" 1))) instructions
				fi
			done
		done
	done
}

zlib() {
	local z=$root/Libraries/zlib/zlib
	own zlib zlib "-include stdint.h -I$z -I$root/Libraries/zlib" "$here/zlib_bench.c" \
		4000000 5 100000 "deflate inflate" -- \
		"$z"/{adler32,compress,crc32,deflate,infback,inffast,inflate,inftrees,trees,uncompr,zutil}.c
}

string() {
	local s=$root/Libraries/libplatform/src/string/generic
	own string libplatform "-include stdint.h -DLONG_BIT=64 -D__FBSDID(x)= -I$here/shim" \
		"$here/string_bench.c" 4096 2000 4096 "strlen strnlen strchr memchr strcmp strncmp memcmp strstr strlcpy strcpy" -- \
		"$s"/{memccpy,memchr,memcmp,strchr,strcmp,strcpy,strlcat,strlcpy,strlen,strncmp,strncpy,strnlen,strstr}.c
}

# apfs: Tests/host/apfs_bench/bench.c, reading two fixtures through the library.
apfs() {
	local lib=$root/Kernel/libapfs level arch dir flags fixture what us
	local extra="-D_GNU_SOURCE -include $here/shim/apfs_clock.h -I$lib/include"
	for fixture in aged compressed; do
		gzip -dc "$root/Tests/fixtures/apfs/$fixture.raw.gz" >"$work/$fixture.raw"
	done
	for level in "${levels[@]}"; do
		for arch in x86_64 arm64; do
			[ "$arch" = x86_64 ] || [ "$cross" = 1 ] || continue
			dir=$work/apfs-$arch-$level
			flags=$(shipped libapfs "$arch" "$level")
			row apfs "$arch" "$level" size \
				"$(build "$dir" "$arch" "$flags" "$extra" "$root/Tests/host/apfs_bench/bench.c" "$lib"/src/*.c)" bytes
			if [ "$arch" = arm64 ]; then
				# The whole bench, once through: its setup is reading too.
				for fixture in aged compressed; do
					row apfs "$arch" "$level" "$fixture-whole" \
						"$(counted "$dir/bench" lib "$fixture" "$work/$fixture.raw" 1)" instructions
				done
				continue
			fi
			for fixture in aged compressed; do
				for what in cold warm rand4k; do
					us=$(for _ in $(seq "$runs"); do
						"$dir/bench" lib "$fixture" "$work/$fixture.raw" 25 |
							field "^$fixture	libapfs	$what	.*run_med_us=([0-9.]+)"
					done | median)
					row apfs "$arch" "$level" "$fixture-$what" "$us" us
				done
			done
		done
	done
}

# compositor: Tests/host/skylight_composite/bench.c. SkyLight is built for the
# host only so far, where forge gives no level; the flags are libapfs's, which
# are the ones every component starts with.
compositor() {
	local srv=$root/PrivateFrameworks/SkyLight/src/server level arch dir flags line
	for level in "${levels[@]}"; do
		for arch in x86_64 arm64; do
			[ "$arch" = x86_64 ] || [ "$cross" = 1 ] || continue
			dir=$work/compositor-$arch-$level
			flags=$(shipped libapfs "$arch" "$level")
			row compositor "$arch" "$level" size \
				"$(build "$dir" "$arch" "$flags" "-I$srv" "$root/Tests/host/skylight_composite/bench.c" \
					"$srv"/{ws_composite,ws_region,ws_cover}.c)" bytes
			[ "$arch" = x86_64 ] || continue
			for _ in $(seq "$runs"); do "$dir/bench"; done >"$dir/out"
			while IFS= read -r line; do
				row compositor "$arch" "$level" "$line" \
					"$(grep -F "bench $line " "$dir/out" | field 'median +([0-9.]+) ms' | median)" ms
			done < <(field '^bench (.*[^ ]) +median ' <"$dir/out" | sort -u)
		done
	done
}

[ "$#" -gt 0 ] || set -- zlib string apfs compositor
for candidate in "$@"; do
	case $candidate in
	zlib | string | apfs | compositor) "$candidate" ;;
	*)
		echo "optimize_levels: no candidate named $candidate" >&2
		exit 2
		;;
	esac
done
