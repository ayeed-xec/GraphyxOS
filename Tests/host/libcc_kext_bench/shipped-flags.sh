# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by the suites that must compile Kernel/libcc_kext as it is shipped
# (ADR-762): the bench and the constant-time suite. It reads shipped-flags.txt,
# the recorded copy of what `forge flags` prints, and compiles the library's
# units with it. Tests/toolchain/shipped-flags asks each suite for its commands
# (--print-commands) and fails when one differs from forge.
#
#   BENCH_SHIPPED_FLAGS   another record, for the test's plant
#   BENCH_TREE            another tree to build, with its own record
#   BENCH_ARCH            another architecture than the host's, for printing
#
# shipped_load <lane>: lane "user" is libcorecrypto, the library of every
# program; "kernel" is libcc_kext, whose flags keep the compiler off the vector
# registers. Returns 77 when nothing is shipped for the architecture.
# shipped_lane_builds: false when the compiler refuses a flag of the lane (gcc
# and the kernel lane); the suite then says so and leaves the lane out.
# shipped_commands <common flags...>: one line a unit, its path and flags.
# shipped_compile <objects dir> <common flags...>: every unit to an object.

shipped_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
# BENCH_TREE names another tree to build (run.sh, for the comparison of two
# commits). It is compiled with its own record, so what shipped before is
# compared with what ships now and a slowdown from the flags is seen. A tree
# from before the record has none: it gets this tree's, and shipped_load says so.
shipped_tree=${BENCH_TREE:-$shipped_root}
shipped_library=$shipped_tree/Kernel/libcc_kext
shipped_record=${BENCH_SHIPPED_FLAGS:-$shipped_tree/Tests/host/libcc_kext_bench/shipped-flags.txt}
shipped_default=
declare -A shipped_own=()
shipped_units=()

shipped_load() {
	local lane=$1 component target row_component row_target row_file row_flags line
	case $lane in
	user) component=libcorecrypto ;;
	kernel) component=libcc_kext ;;
	*)
		echo "error: the lane is user or kernel, not $lane" >&2
		return 2
		;;
	esac
	case ${BENCH_ARCH:-$(uname -m)} in
	x86_64 | amd64) target=x86_64-graphyx ;;
	arm64 | aarch64) target=arm64-graphyx ;;
	*)
		echo "SKIP: the library is not shipped for $(uname -m)"
		return 77
		;;
	esac
	if [ ! -f "$shipped_record" ]; then
		echo "note: $shipped_tree has no record of its flags; it is built with the flags of $shipped_root" >&2
		shipped_record=$shipped_root/Tests/host/libcc_kext_bench/shipped-flags.txt
	fi
	shipped_default=
	shipped_own=()
	while read -r row_component row_target row_file row_flags; do
		[ "$row_component $row_target" = "$component $target" ] || continue
		if [ "$row_file" = "*" ]; then
			shipped_default=$row_flags
		else
			shipped_own[$row_file]=$row_flags
		fi
	done <"$shipped_record"
	if [ -z "$shipped_default" ]; then
		echo "error: $shipped_record has no line for $component on $target" >&2
		return 1
	fi
	shipped_units=()
	while IFS= read -r line; do shipped_units+=("$line"); done < <(find "$shipped_library/src" -name '*.c' | sort)
}

# Whether the compiler on PATH takes every flag of the lane that shipped_load
# read. It is asked to compile nothing with them; its name and what it prints
# for --version prove nothing (gcc run as clang answers with that name). A lane
# it refuses is not built with other flags in their place: gcc has no
# -mno-implicit-float, and -mgeneral-regs-only or -mno-sse make another library
# than the one that ships. shipped_refusal holds the compiler's first words.
# shellcheck disable=SC2034 # read by the suite that sources this
shipped_refusal=
shipped_lane_builds() {
	local flags out
	for flags in "$shipped_default" "${shipped_own[@]}"; do
		# shellcheck disable=SC2086 # the recorded flags are words
		if ! out=$(clang $flags -x c -c -o /dev/null /dev/null 2>&1); then
			# shellcheck disable=SC2034
			shipped_refusal=$(head -n 1 <<<"$out")
			return 1
		fi
	done
}

# The compiler the lanes are built by, for the line a suite prints.
shipped_compiler() {
	clang --version | head -n 1
}

shipped_commands() {
	local unit name
	for unit in "${shipped_units[@]}"; do
		name=${unit#"$shipped_library/"}
		echo "$name $* ${shipped_own[$name]:-$shipped_default}"
	done
}

shipped_compile() {
	local objects=$1 unit name jobs running=0 failed=0
	shift
	mkdir -p "$objects"
	jobs=$(getconf _NPROCESSORS_ONLN)
	for unit in "${shipped_units[@]}"; do
		name=${unit#"$shipped_library/"}
		# shellcheck disable=SC2086 # the recorded flags are words
		clang "$@" ${shipped_own[$name]:-$shipped_default} -c -o "$objects/${name//\//_}.o" "$unit" &
		running=$((running + 1))
		if [ "$running" -ge "$jobs" ]; then
			wait -n || failed=1
			running=$((running - 1))
		fi
	done
	while [ "$running" -gt 0 ]; do
		wait -n || failed=1
		running=$((running - 1))
	done
	return "$failed"
}
