#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Branch coverage for the kernel crypto library (Kernel/libcc_kext).
#
# The library is compiled once with --coverage, every host suite's
# check.c is linked against those same objects and run, and then gcov is
# asked for branch coverage over the whole source tree. extra.c adds the
# calls no suite makes (ECB through the mode accessors and the ChaCha20
# nonce increment). The reported numbers are what gcov measured; nothing is
# rounded in the library's favour.
#
# Coverage is a regression floor, not a correctness proof. Two branch metrics
# are measured and printed, because one without the other hides half the work:
#
#   reached  the decision point ran at all (gcov no longer says "never
#            executed"), so both outgoing edges carry a count, one of them zero
#            when only one side was taken. Floor: COVERAGE_MIN, default 98.
#   taken    the edge itself ran at least once: neither "never executed" nor
#            "taken 0". This is the stronger number, and it is the one that
#            says whether both sides of an error check are exercised. Floor:
#            COVERAGE_MIN_TAKEN, default 84.
#
# The taken floor is a ratchet: it may only be raised (ADR-68). Lowering it is
# a change to this gate's contract, not a test adjustment. The run prints the
# value to raise it to whenever the measurement beats it.
#
# Both metrics exclude exactly what ADR-68 excludes by name, and nothing else:
# a whole file or a function region behind an ISA feature only some CI runners
# have, which CC_CPU_DISABLE switches off. Uncovered branches are always listed.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_coverage.XXXXXX")}
obj="$dir/obj"
mkdir -p "$obj" "$dir/bin"
dir=$(cd "$dir" && pwd)
obj="$dir/obj"
library="$root/Kernel/libcc_kext"
floor=${COVERAGE_MIN:-98}
taken_floor=${COVERAGE_MIN_TAKEN:-84}
line_floor=${COVERAGE_MIN_LINES:-95}

# gcc with gcov, or the stage-1 clang with llvm-cov, whose `gcov` command reads
# clang's --coverage data and prints gcov's format. The corecrypto CI matrix has
# the first and the gates image the second; both set LIBCC_REQUIRE_TOOLCHAIN=1,
# which turns a missing tool into a failure rather than a skip.
if command -v gcc >/dev/null 2>&1 && command -v gcov >/dev/null 2>&1; then
	cover_cc=gcc
	cover_gcov=(gcov)
elif command -v clang >/dev/null 2>&1 && command -v llvm-cov >/dev/null 2>&1; then
	cover_cc=clang
	cover_gcov=(llvm-cov gcov)
else
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcc_kext_coverage: gcc and gcov, or clang and llvm-cov, are required here" >&2
		exit 1
	fi
	echo "libcc_kext_coverage: SKIP: neither gcc/gcov nor clang/llvm-cov is here"
	exit 0
fi

# The gate compiles the library against the vendored XNU headers, which sit in
# front of the platform's own; on Darwin `gcc` is clang, and the two header sets
# collide in malloc/_malloc_type.h before the first unit is compiled.
if [ "$(uname -s)" = Darwin ]; then
	if [ "${LIBCC_REQUIRE_TOOLCHAIN:-0}" = 1 ]; then
		echo "libcc_kext_coverage: the gcov gate needs the Linux toolchain" >&2
		exit 1
	fi
	echo "libcc_kext_coverage: SKIP: the coverage gate needs the Linux toolchain"
	exit 0
fi

# The vendored headers are on the path after ours, the order the kernel uses:
# the registry suite's flip.c names Apple's ccsha1.h and ccsha2.h. The fault
# seam compiles the FIPS failure branches in; a library build never sets it.
cc=("$cover_cc" -O0 -g --coverage -fprofile-update=atomic -std=gnu11 -DCCFIPS_FAULT_INJECTION -I"$library/include"
	-I"$library/src" -I"$library/src/modes"
	-I"$root/Kernel/xnu/EXTERNAL_HEADERS")
# clang records a source path relative to the directory it ran in when the two
# share one, and llvm-cov then cannot open it from $dir.
[ "$cover_cc" != clang ] || cc+=(-fdebug-compilation-dir=/)

[ "$(uname -m)" != x86_64 ] || export CC_CPU_DISABLE=avx512f,avx512ifma,vaes

# in_turn COMMAND: runs it beside the others, one for each processor, and
# all_done waits for them. Counts from programs that end together are added up:
# both gcov runtimes lock the file they add to.
processors=$(getconf _NPROCESSORS_ONLN)
running=0
in_turn() {
	if [ "$running" -ge "$processors" ]; then
		wait -n || exit 1
		running=$((running - 1))
	fi
	"$@" &
	running=$((running + 1))
}
all_done() {
	while [ "$running" -gt 0 ]; do
		wait -n || exit 1
		running=$((running - 1))
	done
}

units=()
while IFS= read -r line; do units+=("$line"); done < <(find "$library/src" -name '*.c' | sort)
objs=()
for src in "${units[@]}"; do
	rel=${src#"$library/src/"}
	o="$obj/${rel%.c}.o"
	mkdir -p "$(dirname "$o")"
	in_turn "${cc[@]}" -c "$src" -o "$o"
	objs+=("$o")
done
all_done

suites=(
	# the longest first, so that the others run beside it
	libcc_kext_he
	libcc_kext libcc_kext_cc libcc_kext_ccm libcc_kext_chacha libcc_kext_cmac
	libcc_kext_cts3 libcc_kext_der libcc_kext_des libcc_kext_dispatch
	libcc_kext_drbg libcc_kext_ed25519 libcc_kext_errors libcc_kext_gcm
	libcc_kext_hkdf libcc_kext_ghash
	libcc_kext_dh libcc_kext_kdf libcc_kext_kmac libcc_kext_kw
	libcc_kext_pbkdf2
	libcc_kext_scrypt
	libcc_kext_ed448
	libcc_kext_p256
	libcc_kext_mlkem
	libcc_kext_mldsa
	libcc_kext_hpke libcc_kext_srp libcc_kext_xwing
	libcc_kext_fips libcc_kext_p384 libcc_kext_rsa_sign libcc_kext_ctrdrbg
	libcc_kext_kprng
	libcc_kext_zp
	libcc_kext_xof libcc_kext_kem libcc_kext_polyzp libcc_kext_ecies
	libcc_kext_vrf libcc_kext_cclr libcc_kext_h2c
	libcc_kext_spake libcc_kext_sae libcc_kext_ckg libcc_kext_sigma
	libcc_kext_registry libcc_kext_ripemd
	libcc_kext_rsa
	libcc_kext_sha3 libcc_kext_table libcc_kext_table2 libcc_kext_x25519
	libcc_kext_xts libcorecrypto_smoke
	libcc_kext_aes_kat libcc_kext_aes_ref libcc_kext_asn1 libcc_kext_blowfish
	libcc_kext_cast libcc_kext_ccn libcc_kext_ctr libcc_kext_des_cksum
	libcc_kext_md2 libcc_kext_md4 libcc_kext_modes
	libcc_kext_rc2 libcc_kext_rc4 libcc_kext_rsa_pub libcc_kext_glue
	libcc_kext_aes_diff libcc_kext_chapoly_diff libcc_kext_digest_diff
	libcc_kext_ec_diff libcc_kext_pqc_diff libcc_kext_rsa_diff libcc_kext_sha3_diff
	libcc_kext_commoncrypto_compat libcc_kext_numbers libcc_kext_keys
)
# The timing (`libcc_kext_ct`) and throughput (`libcc_kext_bench`) suites are
# deliberately absent: they run hundreds of thousands of timed calls and would
# multiply this harness's runtime without covering a line the others miss.
# libcc_kext_mem is absent too: it renames the four libc routines into its own
# object (mem/run.sh), so it adds no coverage of the library's copies.
# The shani unit exists only on x86_64, and its check.c calls it by name.
[ "$(uname -m)" != x86_64 ] || suites+=(libcc_kext_sha1_shani)
# shellcheck disable=SC2317 # called through in_turn
suite_run() {
	local s=$1 input=/dev/null ssrc=()
	# a suite may hold more than its check.c (the registry's flip.c is one)
	while IFS= read -r line; do ssrc+=("$line"); done < <(find "$root/Tests/host/$s" -maxdepth 1 -name '*.c' | sort)
	"${cc[@]}" -o "$dir/bin/$s" "${ssrc[@]}" "${objs[@]}" -lm || return 1
	# the numbers suite reads its cases, the others read nothing
	[ "$s" != libcc_kext_numbers ] || input="$root/Tests/host/$s/cases.txt"
	if ! "$dir/bin/$s" <"$input" >"$dir/bin/$s.log" 2>&1; then
		echo "libcc_kext_coverage: suite $s failed" >&2
		cat "$dir/bin/$s.log" >&2
		return 1
	fi
}
for s in "${suites[@]}"; do
	in_turn suite_run "$s"
done
all_done

# The symmetric suite's own half goes through CommonCrypto's published bridge,
# which wants CommonCrypto's headers; the bridge itself is not measured.
s=libcc_kext_symmetric
mkdir -p "$dir/include/CommonCrypto"
for header in "$root"/Libraries/libcommonCrypto/include/*.h; do
	link="$dir/include/CommonCrypto/$(basename "$header")"
	[ -e "$link" ] || ln -s "$header" "$link"
done
"$cover_cc" -std=gnu11 -w -I"$library/include" -I"$root/Libraries/libcommonCrypto/lib" \
	-I"$dir/include" '-D__unused=__attribute__((unused))' --coverage \
	-o "$dir/bin/$s" "$root/Tests/host/$s/bridge.c" \
	"$root/Libraries/libcommonCrypto/lib/corecryptoSymmetricBridge.c" "${objs[@]}" -lm
if ! "$dir/bin/$s" >"$dir/bin/$s.log" 2>&1; then
	echo "libcc_kext_coverage: suite $s failed" >&2
	cat "$dir/bin/$s.log" >&2
	exit 1
fi

# The published CommonCrypto over the same objects: what it makes of wrong keys,
# short room and no memory is what the public-key code's error paths are for.
s=libcommonCrypto
if ! bash "$root/Tests/host/$s/interface.sh" "$dir/$s" "$dir/bin/$s" "$cover_cc" --coverage -- \
	"${objs[@]}" >"$dir/bin/$s.build" 2>&1; then
	cat "$dir/bin/$s.build" >&2
	exit 1
fi
if ! "$dir/bin/$s" >"$dir/bin/$s.log" 2>&1; then
	echo "libcc_kext_coverage: suite $s failed" >&2
	cat "$dir/bin/$s.log" >&2
	exit 1
fi

# Functions no suite reaches, called here so their branches are measured.
"${cc[@]}" -o "$dir/bin/extra" "$root/Tests/host/libcc_kext_coverage/extra.c" "${objs[@]}" -lm
if ! "$dir/bin/extra" >"$dir/bin/extra.log" 2>&1; then
	echo "libcc_kext_coverage: suite extra failed" >&2
	cat "$dir/bin/extra.log" >&2
	exit 1
fi
# Same driver again with the accelerated backends disabled: the suites above
# run with them selected, so this is the only pass over the portable paths.
# The two runs merge in the .gcda files, which is what the gate counts.
if ! CC_NO_ACCEL=1 "$dir/bin/extra" >"$dir/bin/extra_scalar.log" 2>&1; then
	echo "libcc_kext_coverage: suite extra (scalar) failed" >&2
	cat "$dir/bin/extra_scalar.log" >&2
	exit 1
fi
# The CC_CPU_DISABLE parser runs once per process, so each value is its own
# pass: "all" and a typo fail closed, a list clears only the names it lists.
for v in all aes "aes,,nosuchthing"; do
	if ! CC_CPU_DISABLE="${CC_CPU_DISABLE:+$CC_CPU_DISABLE,}$v" "$dir/bin/extra" >"$dir/bin/extra_disable.log" 2>&1; then
		echo "libcc_kext_coverage: suite extra (CC_CPU_DISABLE=$v) failed" >&2
		cat "$dir/bin/extra_disable.log" >&2
		exit 1
	fi
done
# The FIPS self-tests' failure branches: one injected fault per site, then the
# same sweep on the portable backends.
"${cc[@]}" -I"$library/src/fips" -o "$dir/bin/fips_fault" \
	"$root/Tests/host/libcc_kext_coverage/fips_fault.c" "${objs[@]}" -lm
if ! "$dir/bin/fips_fault" >"$dir/bin/fips_fault.log" 2>&1; then
	echo "libcc_kext_coverage: suite fips_fault failed" >&2
	cat "$dir/bin/fips_fault.log" >&2
	exit 1
fi
if ! CC_NO_ACCEL=1 "$dir/bin/fips_fault" >"$dir/bin/fips_fault_scalar.log" 2>&1; then
	echo "libcc_kext_coverage: suite fips_fault (scalar) failed" >&2
	cat "$dir/bin/fips_fault_scalar.log" >&2
	exit 1
fi
for src in "${units[@]}"; do
	rel=${src#"$library/src/"}
	(cd "$dir" && "${cover_gcov[@]}" -b -c -o "$obj/${rel%/*}" "$src" >>"$dir/gcov.txt" 2>&1)
done

# A source gcov could not open has an empty report, which would count as covered.
# A missing data file is not that: the unit never ran, and gcov reports it so.
if grep -v 'cannot open data file, assuming not executed$' "$dir/gcov.txt" |
	grep -E 'No such file|[Cc]annot open|Could not open' >&2; then
	echo "libcc_kext_coverage: gcov did not read every source" >&2
	exit 1
fi

# Named line-coverage exclusions: only code whose ISA features CC_CPU_DISABLE
# switches off above, every entry behind the cc_cpu_has() check that then keeps
# it from running. The list is checked, not trusted: a missing guard fails the run.
# source|region|file holding the guard|guard feature|why
exclusions=(
	"src/arch/x86_64/aes_vaes.c|all|src/modes/aes_dispatch.c|CC_CPU_VAES|VAES and VPCLMUL kernels, dispatched on cc_cpu_has(CC_CPU_VAES)"
	"src/modes/chacha20.c|fn:chacha20_blocks16|src/modes/chacha20.c|CC_CPU_AVX512F|the sixteen-block pass, pinned to AVX-512F by its target attribute"
	"src/modes/poly1305.c|fn:poly1305_blocks_avx512|src/modes/poly1305.c|CC_CPU_AVX512F|the eight-lane pass, pinned to AVX-512F by its target attribute"
	"src/modes/poly1305.c|fn:poly1305_blocks_ifma|src/modes/poly1305.c|CC_CPU_AVX512IFMA|the sixteen-block pass, pinned to AVX-512 IFMA by its target attribute"
)

excl_whole=""
excl_spans=""
for e in "${exclusions[@]}"; do
	IFS='|' read -r esrc region guard_file feature why <<<"$e"
	gname=$(basename "$esrc")
	if ! grep -q "cc_cpu_has($feature)" "$library/$guard_file"; then
		echo "libcc_kext_coverage: exclusion '$esrc' is not behind cc_cpu_has($feature) in $guard_file" >&2
		exit 1
	fi
	if [ "$region" = all ]; then
		excl_whole="$excl_whole $gname"
	else
		fn=${region#fn:}
		start=$(grep -n "$fn" "$library/$esrc" | grep -E '^[0-9]+:(static )?.*\b'"$fn"'(\(|$)' | head -1 | cut -d: -f1)
		if [ -z "$start" ]; then
			echo "libcc_kext_coverage: exclusion region '$region' not found in $esrc" >&2
			exit 1
		fi
		end=$(awk -v s="$start" 'NR >= s && n && /^}/ { print NR; exit } /^{/ { n = 1 }' "$library/$esrc")
		excl_spans="$excl_spans;$gname:$start:$end"
	fi
done
excl_whole=${excl_whole# }
excl_spans=${excl_spans#;}

read -r total un_reached un_taken lines_run lines_off excl_run excl_off excl_branch < <(
	awk -v whole="$excl_whole" -v spans="$excl_spans" -v perfile="$dir/untaken_by_file.txt" '
	BEGIN {
		printf "" > perfile
		n = split(whole, w, " "); for (i = 1; i <= n; i++) ALL[w[i]] = 1
		m = split(spans, s, ";"); for (i = 1; i <= m; i++) {
			split(s[i], p, ":"); F[i] = p[1]; LO[i] = p[2] + 0; HI[i] = p[3] + 0
		}
	}
	function excluded(b, l,   i) {
		if (b in ALL) return 1
		for (i = 1; i <= m; i++) if (F[i] == b && l >= LO[i] && l <= HI[i]) return 1
		return 0
	}
	FNR == 1 {
		base = FILENAME; sub(/.*\//, "", base); sub(/\.gcov$/, "", base)
		skip = (base in ALL); ln = -1
	}
	/^branch / {
		if (skip) xb++; else {
			tb++
			untaken = ($0 ~ /never executed|taken 0(\.0+)?(%| |$)/)
			if ($0 ~ /never executed/) ur++
			if (untaken) { ut++; UB[base]++ }
		}
		next
	}
	/^ *[-0-9#+*]*#*\*?:/ || /^ *#####:/ {
		off = ($0 ~ /^ *#####:/)
		split($0, a, ":"); if (a[2] + 0 > 0) ln = a[2] + 0
		skip = excluded(base, ln)
		if (skip) { if (off) xo++; else xr++ } else { if (off) ol++; else rl++ }
	}
	END {
		for (b in UB) print UB[b], b > perfile
		printf "%d %d %d %d %d %d %d %d\n", tb, ur, ut, rl, ol, xr, xo, xb
	}
	' "$dir"/*.gcov)

total=${total:-0} un_reached=${un_reached:-0} un_taken=${un_taken:-0}
lines_run=${lines_run:-0} lines_off=${lines_off:-0}
lines_total=$((lines_run + lines_off))
if [ "$total" -eq 0 ] || [ "$lines_total" -eq 0 ]; then
	echo "libcc_kext_coverage: nothing was measured ($total branches, $lines_total lines)" >&2
	exit 1
fi
raw_lines_total=$((lines_total + excl_run + excl_off))
raw_lines_percent=$((lines_run * 100 / (raw_lines_total ? raw_lines_total : 1)))
lines_percent=$((lines_run * 100 / (lines_total ? lines_total : 1)))
percent=$((total ? (total - un_reached) * 100 / total : 100))
taken_percent=$((total ? (total - un_taken) * 100 / total : 100))

if [ "${#exclusions[@]}" -gt 0 ]; then
	echo "libcc_kext_coverage: named line-coverage exclusions ($excl_run executable, $excl_off unexecuted lines, $excl_branch branches)"
	for e in "${exclusions[@]}"; do
		IFS='|' read -r esrc region guard_file feature why <<<"$e"
		echo "  $esrc $region: $why (guarded by cc_cpu_has($feature) in $guard_file; only some runners have $feature, so this gate switches it off)"
	done
fi

echo "libcc_kext_coverage: per-file unexecuted lines"
for f in "$dir"/*.gcov; do
	n=$(grep -cE '^ *#####:' "$f" || true)
	[ "$n" -eq 0 ] || printf '  %4d  %s\n' "$n" "$(basename "$f" .gcov)"
done | sort -n || true

echo "libcc_kext_coverage: per-file untaken branches (top 10)"
i=0
while read -r n b; do
	i=$((i + 1)); [ "$i" -le 10 ] || break
	printf '  %4d  %s\n' "$n" "$b"
done < <(sort -k1,1nr -k2 "$dir/untaken_by_file.txt")

echo "libcc_kext_coverage: artifacts in $dir"

status=0
if [ "$percent" -lt "$floor" ]; then
	echo "libcc_kext_coverage: branch coverage reached ${percent}% is below the ${floor}% floor" >&2
	status=1
fi
if [ "$taken_percent" -lt "$taken_floor" ]; then
	echo "libcc_kext_coverage: branch coverage taken ${taken_percent}% is below the ${taken_floor}% ratchet" >&2
	status=1
fi
if [ "$lines_percent" -lt "$line_floor" ]; then
	echo "libcc_kext_coverage: line coverage ${lines_percent}% is below the ${line_floor}% floor" >&2
	status=1
fi
echo "libcc_kext_coverage: $total branches after named exclusions; reached $((total - un_reached)) (${percent}%, floor ${floor}%); taken $((total - un_taken)) (${taken_percent}%, ratchet ${taken_floor}% — may only be raised, ADR-68)"
if [ "$taken_percent" -gt "$taken_floor" ]; then
	echo "libcc_kext_coverage: the taken ratchet may be raised to ${taken_percent}% (COVERAGE_MIN_TAKEN)"
fi
echo "libcc_kext_coverage: $lines_total lines after named exclusions, $lines_off unexecuted (${lines_percent}%; raw ${raw_lines_percent}% of $raw_lines_total)"
[ "$status" -ne 0 ] || echo "libcc_kext_coverage: every floor held"
exit "$status"
