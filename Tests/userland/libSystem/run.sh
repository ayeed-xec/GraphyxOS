#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds the libSystem umbrella for x86_64 and arm64 and, for each, checks that
# libSystem.B.dylib:
#
#   1. has install name /usr/lib/libSystem.B.dylib, version 1356.0.0,
#      compatibility version 1.0.0 (MH_DYLIB), and is not itself part of an
#      umbrella: Apple's linker lets nothing link such a library directly;
#   2. re-exports exactly the built members of
#      Libraries/libSystem/requiredlibs and loads no other dylib;
#   3. passes forge check-links: every undefined symbol is exported by a
#      re-exported member;
#   4. installs the compatibility symlinks (libSystem.dylib, libc.dylib ...
#      libgcc_s.1.dylib) and the System.framework links;
#   5. a dylib linked only with -lSystem through the staged sysroot resolves
#      one symbol from each re-exported member;
#   6. syntax-checks the public System/surface.h header.
#
# Each forge invocation writes into a fresh directory under
# ${BUILD_DIR:-$root/build}/tests (AGENTS.md).

set -euo pipefail

if [ -z "${FORGE:-}" ]; then
    echo "libSystem: FORGE is not set (run through forge test)" >&2
    exit 1
fi
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
tests="${BUILD_DIR:-$root/build}/tests"
mkdir -p "$tests"
out=$(mktemp -d "$tests/libSystem.XXXXXX")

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
    local headers dylib_id
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    dylib_id=$(grep -A5 'cmd LC_ID_DYLIB' <<<"$headers") &&
        grep -q 'name /usr/lib/libSystem.B.dylib ' <<<"$dylib_id" &&
        grep -q 'current version 1356.0.0' <<<"$headers" &&
        grep -q 'compatibility version 1.0.0' <<<"$headers" &&
        ! grep -q 'cmd LC_SUB_FRAMEWORK' <<<"$headers"
}

# expected_reexports: the install names of the built members, sorted.
expected_reexports() {
    cat <<'EOF' | LC_ALL=C sort
/usr/lib/system/libcorecrypto.dylib
/usr/lib/system/libcache.dylib
/usr/lib/system/libcommonCrypto.dylib
/usr/lib/system/libcompiler_rt.dylib
/usr/lib/system/libcopyfile.dylib
/usr/lib/system/libdispatch.dylib
/usr/lib/system/libdyld.dylib
/usr/lib/system/libkeymgr.dylib
/usr/lib/system/libmacho.dylib
/usr/lib/system/libremovefile.dylib
/usr/lib/system/libsystem_asl.dylib
/usr/lib/system/libsystem_blocks.dylib
/usr/lib/system/libsystem_c.dylib
/usr/lib/system/libsystem_collections.dylib
/usr/lib/system/libsystem_configuration.dylib
/usr/lib/system/libsystem_coreservices.dylib
/usr/lib/system/libsystem_darwin.dylib
/usr/lib/system/libsystem_dnssd.dylib
/usr/lib/system/libsystem_info.dylib
/usr/lib/system/libsystem_kernel.dylib
/usr/lib/system/libsystem_m.dylib
/usr/lib/system/libsystem_malloc.dylib
/usr/lib/system/libsystem_notify.dylib
/usr/lib/system/libsystem_platform.dylib
/usr/lib/system/libsystem_pthread.dylib
/usr/lib/system/libsystem_sandbox.dylib
/usr/lib/system/libsystem_trace.dylib
/usr/lib/system/libunwind.dylib
/usr/lib/system/libxpc.dylib
EOF
}

reexports() {
    local headers loads got
    headers=$(llvm-objdump --macho --private-headers "$1") || return 1
    loads=$(grep -c 'cmd LC_LOAD_DYLIB' <<<"$headers" || true)
    if [ "$loads" -ne 0 ]; then
        echo "LC_LOAD_DYLIB count: $loads"
        return 1
    fi
    got=$(grep -A3 'cmd LC_REEXPORT_DYLIB' <<<"$headers" |
        while IFS= read -r line; do
            if [[ $line =~ ^[[:space:]]*name[[:space:]]+([^[:space:]]+)[[:space:]]+\(offset ]]; then
                printf '%s\n' "${BASH_REMATCH[1]}"
            fi
        done | LC_ALL=C sort)
    [ "$got" = "$(expected_reexports)" ] || {
        diff <(expected_reexports) <(printf '%s\n' "$got")
        return 1
    }
}

layout() {
    local lib=$1/sysroot/libSystem/usr/lib
    local fw=$1/sysroot/libSystem/System/Library/Frameworks/System.framework name
    [ "$(readlink "$lib/libSystem.dylib")" = libSystem.B.dylib ] || {
        echo "libSystem.dylib: $(readlink "$lib/libSystem.dylib" || true)"
        return 1
    }
    for name in libc libinfo libm libpthread libdbm libpoll libdl \
        librpcsvc libproc libgcc_s.1; do
        [ "$(readlink "$lib/$name.dylib")" = libSystem.dylib ] || {
            echo "$name.dylib: $(readlink "$lib/$name.dylib" || true)"
            return 1
        }
    done
    [ "$(readlink "$fw/Versions/Current")" = B ] || return 1
    [ "$(readlink "$fw/PrivateHeaders")" = Versions/Current/PrivateHeaders ] || return 1
    [ "$(readlink "$fw/Resources")" = Versions/Current/Resources ] || return 1
    [ "$(readlink "$fw/System")" = Versions/Current/System ] || return 1
    [ "$(readlink "$fw/Versions/B/System")" = ../../../../../../usr/lib/libSystem.B.dylib ] || return 1
}

# link_probe <arch> <build>: compiles a dylib that takes the address of one
# symbol from each re-exported member and links it against -lSystem only,
# through the staged compatibility symlink.
link_probe() {
    local arch=$1 sysroot=$2/sysroot
    local src=$out/probe-$arch.c obj=$out/probe-$arch.o dylib=$out/probe-$arch.dylib
    cat > "$src" <<'EOF'
typedef void (*raw_fn)(void);
extern int fork(void);
extern unsigned long mach_absolute_time(void);
extern void os_unfair_lock_lock(void *);
extern int pthread_create(void *, const void *, void *(*)(void *), void *);
extern void *malloc(unsigned long);
extern void *_Block_copy(const void *);
extern void dispatch_async_f(void *, void *, void (*)(void *));
extern unsigned long long __udivti3(unsigned long long, unsigned long long,
    unsigned long long, unsigned long long);
extern const void *ccaes_cbc_encrypt_mode(void);
extern unsigned char *CC_SHA256(const void *, unsigned int, unsigned char *);
extern double sin(double);
extern void *xpc_dictionary_create(const void *, const void *const *, unsigned long);
extern unsigned int _dyld_image_count(void);

__attribute__((used)) static raw_fn const probe_table[] = {
    (raw_fn)fork,
    (raw_fn)mach_absolute_time,
    (raw_fn)os_unfair_lock_lock,
    (raw_fn)pthread_create,
    (raw_fn)malloc,
    (raw_fn)_Block_copy,
    (raw_fn)dispatch_async_f,
    (raw_fn)__udivti3,
    (raw_fn)ccaes_cbc_encrypt_mode,
    (raw_fn)CC_SHA256,
    (raw_fn)sin,
    (raw_fn)xpc_dictionary_create,
    (raw_fn)_dyld_image_count,
};
EOF
    local -a libdirs=()
    local d s syms
    # libdyld stages at its installed path, usr/lib/system; the other members
    # stage in usr/lib.
    for d in "$sysroot"/*/usr/lib "$sysroot"/*/usr/lib/system; do
        [ -d "$d" ] || continue
        libdirs+=(-L"$d")
    done
    clang --target="$arch-graphyx-macosx26.5" -ffreestanding -nostdlibinc \
        -isysroot "$sysroot" -c "$src" -o "$obj" || return 1
    ld64.lld -arch "$arch" -platform_version macos 26.5 26.5 -fixup_chains \
        -dylib -o "$dylib" "$obj" "${libdirs[@]}" -lSystem || return 1
    local load
    load=$(llvm-objdump --macho --private-headers "$dylib") || return 1
    load=$(grep -A3 'cmd LC_LOAD_DYLIB' <<<"$load" || true)
    grep -q 'name /usr/lib/libSystem.B.dylib ' <<<"$load" || {
        echo "probe does not load /usr/lib/libSystem.B.dylib"
        return 1
    }
    syms=$(llvm-nm -m "$dylib") || return 1
    for s in _fork _mach_absolute_time _os_unfair_lock_lock _pthread_create \
        _malloc __Block_copy _dispatch_async_f ___udivti3 \
        _ccaes_cbc_encrypt_mode _CC_SHA256 _sin _xpc_dictionary_create \
        __dyld_image_count; do
        grep -q "(undefined) external $s (from lib" <<<"$syms" || {
            echo "probe symbol $s is not bound to a library"
            llvm-nm -m "$dylib" | grep "$s" || true
            return 1
        }
    done
}

header_probe() {
    local arch=$1 probe=$out/header-$1.c
    cat > "$probe" <<'EOF'
#include <System/surface.h>
double probe(double x)
{
    char *p = malloc(16);
    free(p);
    return sin(x) + cos(x) + sqrt(fabs(floor(x))) + strlen("probe");
}
EOF
    clang --target="$arch-graphyx-macosx26.5" -ffreestanding -nostdlibinc \
        -isystem "$root/Manifests/libSystem/include" -fsyntax-only "$probe"
}

for arch in x86_64 arm64; do
    if ! BUILD_DIR=$out "$FORGE" --root "$root" build -t "$arch-graphyx" libSystem >"$out/$arch.log" 2>&1; then
        tail -n 20 "$out/$arch.log" >&2
        echo "libSystem: forge build -t $arch-graphyx failed" >&2
        failed=$((failed + 6))
        continue
    fi
    dylib=$out/$arch-graphyx/libSystem/libSystem.B.dylib
    check "$arch: identity" identity "$dylib"
    check "$arch: re-exports the built members" reexports "$dylib"
    check "$arch: link subset" env BUILD_DIR="$out" "$FORGE" --root "$root" \
        check-links -t "$arch-graphyx" libSystem
    check "$arch: compatibility symlinks and framework links" layout "$out/$arch-graphyx"
    check "$arch: link probe through -lSystem" link_probe "$arch" "$out/$arch-graphyx"
    check "$arch: public System header probe" header_probe "$arch"
done

echo "libSystem: $passed passed, $failed failed"
[ "$failed" -eq 0 ]
