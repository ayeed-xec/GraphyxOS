#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libsystem_m component for x86_64 and arm64 and, for each, checks
# that libsystem_m.dylib:
#
#   1. has install name /usr/lib/system/libsystem_m.dylib, version 3312.100.1,
#      compatibility version 1.0.0 and umbrella System (MH_DYLIB);
#   2. links only the declared sibling libsystem_platform.dylib;
#   3. passes forge check-links: every undefined symbol is exported by a declared
#      dependency;
#   4. exports exactly the symbols in Docs/spec/libsystem_m-exports.md for both
#      targets;
#   5. exports the named core math, complex and fenv entry points;
#   6. syntax-checks the public math headers against the staged sysroot.
#
# Each forge invocation writes into a fresh directory under
# ${BUILD_DIR:-$root/build}/tests (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libsystem_m: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libsystem_m.XXXXXX")

passed=0
failed=0
check() {
    local what=$1
    shift
    if "$@" >"$out/check.log" 2>&1; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAIL: $what" >&2
        head -n 20 "$out/check.log" >&2
    fi
}

identity() {
    local headers dylib_id umbrella
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    dylib_id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") &&
        grep -q 'name /usr/lib/system/libsystem_m.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 3312.100.1' <<<"$headers" &&
        grep -q 'compatibility version 1.0.0' <<<"$headers" &&
        umbrella=$(grep -A5 'cmd LC_SUB_FRAMEWORK' <<<"$headers") &&
        grep -q 'umbrella System ' <<<"$umbrella"
}

links_lower() {
    local headers load count
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$headers") || return 1
    count=$(grep -c 'cmd LC_LOAD_DYLIB' <<<"$headers") &&
        [ "$count" -eq 1 ] &&
        grep -q 'name /usr/lib/system/libsystem_platform.dylib ' <<<"$load"
}

exports() {
    local dylib=$1 defined symbol
    shift
    defined=$(llvm-nm -gUj "$dylib")
    for symbol in "$@"; do
        if ! grep -qxF -- "$symbol" <<<"$defined"; then
            echo "missing export: $symbol"
            return 1
        fi
    done
}

# expected_exports <spec> <arch>: the symbols the spec lists for both targets
# plus the arch's own paragraph.
expected_exports() {
    local spec=$1 arch=$2 line pre mk rest tok i inbody=0 grp='' oldifs=''
    local -A both=() only=()
    local -a parts=()
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
            '## Gap'*) break ;;
            '## '*)
                inbody=1
                continue
                ;;
        esac
        if [ "$inbody" = 0 ] || [ -z "$line" ]; then continue; fi
        rest=$line
        while [ -n "$rest" ]; do
            if [[ $rest =~ ^(.*)x86_64\ only:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=x86_64 rest=${BASH_REMATCH[2]}
            elif [[ $rest =~ ^(.*)arm64\ only:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=arm64 rest=${BASH_REMATCH[2]}
            elif [[ $rest =~ ^(.*)Both\ targets:(.*)$ ]]; then
                pre=${BASH_REMATCH[1]} mk=both rest=${BASH_REMATCH[2]}
            else
                pre=$rest; mk=''; rest=''
            fi
            oldifs=$IFS
            IFS='`' read -r -a parts <<< "$pre"
            IFS=$oldifs
            for ((i = 1; i < ${#parts[@]}; i += 2)); do
                tok=${parts[i]}
                [[ $tok == _* || $tok == \$* ]] || continue
                if [ "$grp" = both ]; then both[$tok]=1
                elif [ "$grp" = "$arch" ]; then only[$tok]=1
                fi
            done
            if [ -n "$mk" ]; then grp=$mk; fi
        done
    done < "$spec"
    printf '%s\n' "${!both[@]}" "${!only[@]}" | sort -u
}

export_list() {
    diff -u <(expected_exports "$1" "$2") <(llvm-nm -gUj "$3" | sort -u)
}

# headers_probe <arch> <build-dir>: syntax-checks the staged public math
# headers and their clean-room extensions for the target.
headers_probe() {
    local arch=$1 build=$2 sysroot=$2/sysroot dir probe=$out/probe.c
    local -a flags=(--target="$arch-graphyx-macosx26.5" -nostdlibinc -fblocks -std=gnu11)
    flags+=(-isystem "$build/libsystem_m/gen")
    for dir in "$sysroot"/*; do
        [ -d "$dir/usr/include" ] && flags+=(-isystem "$dir/usr/include")
        [ -d "$dir/usr/local/include" ] && flags+=(-isystem "$dir/usr/local/include")
    done
    cat > "$probe" <<'EOF'
#include <fenv.h>
#include <math.h>
#include <complex.h>
#include <tgmath.h>

double probe(double x)
{
    double _Complex z = cexp(CMPLX(0.0, x));
    fenv_t env;
    fegetenv(&env);
    return sin(x) + cabs(z) + lgamma(x) + fma(x, x, x);
}
EOF
    clang "${flags[@]}" -fsyntax-only "$probe"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libsystem_m >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libsystem_m: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/libsystem_m/libsystem_m.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: links only libsystem_platform" links_lower "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libsystem_m
    check "$arch: export list matches Docs/spec/libsystem_m-exports.md" \
        export_list "$root/Docs/spec/libsystem_m-exports.md" "$arch" "$dylib"
    check "$arch: core exports" exports "$dylib" \
        _sin _cos _tan _asin _acos _atan _atan2 _sinh _cosh _tanh _exp \
        _exp2 _expm1 _log _log2 _log10 _log1p _pow _sqrt _cbrt _hypot \
        _fabs _fmod _floor _ceil _trunc _round _rint _nearbyint _frexp \
        _ldexp _modf _remquo _copysign _nextafter _nan _fma _sinpi _cospi \
        _tgamma _lgamma _erf _j0 _y0 _ccos _csin _cpow _csqrt _clog _cexp \
        _feclearexcept _fetestexcept _fegetround _fesetround _fegetenv \
        _fesetenv _feraiseexcept
    check "$arch: public math headers probe" headers_probe "$arch" "$out/$arch-graphyx"
done

echo "libsystem_m: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
