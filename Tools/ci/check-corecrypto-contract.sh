#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# `Kernel/libcc_kext/include/corecrypto/` is the corecrypto interface the kernel
# compiles against (ADR-12): Apple's corecrypto sources and headers are pruned
# from the vendored tree (`VENDORS`), so nothing else in the tree declares
# `ccdigest_ctx`, `ccdrbg_generate`, or `ccdigest_info` for it.
#
# This gate compiles every libcc_kext unit against that one header root in
# freestanding mode, with no other include path: a unit that quietly relied on a
# private relative header, or that declares a struct, macro, or function shape
# the shipped headers do not, fails here rather than in a kernel build that has
# to be read to find out.
#
# It is a ratchet: Tools/ci/corecrypto-contract.txt lists the units still
# written against something other than the shipped headers, and the gate fails
# when a unit outside that list disagrees, or when a listed unit now compiles
# (the entry is then stale and must go). It may only shrink; today it is empty.
#
# usage: check-corecrypto-contract.sh [--write]
#        --write regenerates the list from the tree
set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root" || exit 1

list=Tools/ci/corecrypto-contract.txt
if [ -n "${CC:-}" ]; then
	cc=$CC
elif command -v clang >/dev/null 2>&1; then
	cc=clang
else
	cc=cc
fi
own=Kernel/libcc_kext/include
# The contract is a kernel contract: no host header may stand in for one the
# kernel does not have. Only the compiler's own headers and the declarations
# under Tools/ci/freestanding/include (a model of what XNU's <string.h>
# provides) are on the path.
shim=Tools/ci/freestanding/include
# res is the compiler's own include directory: -print-file-name=include names
# it on clang, and the resource dir plus /include is the same directory.
res=$("$cc" -print-file-name=include 2>/dev/null || true)
if [ -z "$res" ] || [ ! -f "$res/stddef.h" ]; then
	res=$("$cc" -print-resource-dir 2>/dev/null || true)
	if [ -n "$res" ] && [ -f "$res/include/stddef.h" ]; then
		res=$res/include
	fi
fi
if [ -z "$res" ] || [ ! -f "$res/stddef.h" ]; then
	echo "error: cannot find the compiler include directory for $cc" >&2
	exit 1
fi
write=0

[ "${1:-}" = "--write" ] || [ -z "${1:-}" ] || {
	echo "usage: $0 [--write]" >&2
	exit 2
}
[ "${1:-}" = "--write" ] && write=1

if ! command -v "$cc" >/dev/null 2>&1; then
	echo "error: $cc is required for the corecrypto contract gate." >&2
	exit 1
fi
if [ ! -d "$own/corecrypto" ]; then
	echo "error: $own/corecrypto is missing; the gate cannot judge the contract." >&2
	exit 1
fi

units=()
units_n=0
while IFS= read -r unit; do
	units+=("$unit")
	units_n=$((units_n + 1))
done < <(find Kernel/libcc_kext/src -name '*.c' | LC_ALL=C sort)

# A scan rather than a map: bash 3.2 runs this gate and has no associative
# arrays. The contract list holds a few dozen paths.
order=()
listed_has() {
	local i=0
	while [ "$i" -lt "${#order[@]}" ]; do
		if [ "${order[$i]}" = "$1" ]; then
			return 0
		fi
		i=$((i + 1))
	done
	return 1
}
if [ -f "$list" ]; then
	order_n=0
	while IFS= read -r line || [ -n "$line" ]; do
		case $line in '' | '#'*) continue ;; esac
		case $line in
		*' '*) echo "error: $list: '$line' is not a path." >&2; exit 1 ;;
		esac
		order+=("$line")
		order_n=$((order_n + 1))
	done <"$list"
fi

diverge=()
diverge_n=0
# The array is spelled ${diverge[@]+"${diverge[@]}"} everywhere it is walked:
# bash 3.2 under set -u answers "${diverge[@]}" for an empty array with an
# unbound-variable error, and an empty divergence list is the gate's success.
for unit in "${units[@]}"; do
	if ! out=$("$cc" -std=gnu11 -ffreestanding -nostdinc -DKERNEL -D__KERNEL__ \
		-isystem "$res" -isystem "$shim" -fsyntax-only -I "$own" "$unit" 2>&1); then
		diverge+=("$unit")
		diverge_n=$((diverge_n + 1))
		if [ -n "${VERBOSE:-}" ]; then
			shown=0
			while IFS= read -r line && [ "$shown" -lt 3 ]; do
				printf '  %s: %s\n' "$unit" "$line" >&2
				shown=$((shown + 1))
			done <<<"$out"
		fi
	fi
done

if [ "$write" -eq 1 ]; then
	{
		printf '# SPDX-License-Identifier: BSD-2-Clause\n'
		printf '# Copyright (c) 2026 The GRAPHYX Authors\n'
		printf '#\n'
		printf '# libcc_kext units that do not compile against the shipped\n'
		printf '# corecrypto headers in %s alone.\n' "$own/corecrypto"
		printf '# Regenerate with: Tools/ci/check-corecrypto-contract.sh --write\n'
		printf '# The list may only shrink: a unit that compiles must be removed\n'
		printf '# from it, and the gate fails on an entry that is stale.\n'
		if [ "${#diverge[@]}" -gt 0 ]; then
			printf '%s\n' "${diverge[@]}"
		fi
	} >"$list"
	printf 'wrote %s: %d of %d units diverge\n' "$list" "${#diverge[@]}" "${#units[@]}"
	exit 0
fi

diverged_has() {
	local i=0
	while [ "$i" -lt "$diverge_n" ]; do
		if [ "${diverge[$i]}" = "$1" ]; then
			return 0
		fi
		i=$((i + 1))
	done
	return 1
}
for unit in "${diverge[@]+"${diverge[@]}"}"; do
	listed_has "$unit" || printf 'diverges: %s\n' "$unit"
done

new=0
for unit in "${diverge[@]+"${diverge[@]}"}"; do
	listed_has "$unit" || new=$((new + 1))
done
stale=0
for unit in "${order[@]+"${order[@]}"}"; do
	if ! diverged_has "$unit"; then
		printf 'fixed, remove from %s: %s\n' "$list" "$unit"
		stale=$((stale + 1))
	fi
done

printf 'corecrypto contract: %d of %d units diverge, %d listed, %d new, %d fixed\n' \
	"$diverge_n" "$units_n" "$order_n" "$new" "$stale"
[ "$new" -eq 0 ] && [ "$stale" -eq 0 ]
