#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Proves that every framework source we own (Frameworks/*/src/*.c) compiles
# through the S13 seam for the targets forge builds frameworks for:
# arm64-graphyx-darwin and x86_64-graphyx-darwin, plus riscv64-graphyx-elf. arm64 and
# x86_64 objects are read back to check that their Mach-O header names the
# architecture they were asked for, so a compiler that ignores -target, or one
# that writes ELF for a Darwin triple, cannot pass.
#
# The gate then links. All of an architecture's objects -- every framework
# source and the objc4 message-send substrate -- are relocatable-linked against
# a stub that stands in for S13 and for the symbols the compiler itself emits,
# and the undefined symbols left over must be framework cross-references
# (CF/CG/CT/NS) only. A source that reaches for anything else -- printf, a
# bare file call, a libm function surface.h does not name -- fails here with
# the symbol in the message. No sysroot is used; this gate covers the sources,
# the seam and the link, not a working program.
#
#   Tools/ci/check-arch.sh                    # riscv64 leg skipped if no RISC-V compiler
#   Tools/ci/check-arch.sh --require-riscv64  # a skipped riscv64 leg is a failure
#
# CC names the compiler for the Mach-O targets (default clang), as in
# Tests/apps/ui-runtime/run-host.sh.
#
# riscv64, and why LLVM is never asked for its Mach-O container (ADR-44): the
# RISC-V ISA and the seam are proved by compiling every source for
# riscv64-graphyx-elf -- the tree's own name for its riscv64 ELF targets, the
# same triple forge's riscv64-uefi and riscv64-testkernel targets use, and one
# clang accepts: the vendor field is free, so no compiler treats it as an
# unknown triple -- and reading each object's ELF header back (ELFCLASS64,
# little-endian, e_machine 243) instead of trusting the exit status. The Mach-O
# container for riscv64 is deliberately not requested from LLVM, and this is
# measured, not assumed: Apple's clang cannot target riscv64 at all, and LLVM
# 18.1.8, 21.1.6 and 22.1.6 -- clang and llc alike -- write ELF (7f 45 4c 46) even for a
# riscv64 Darwin triple (exact spellings in ADR-44; the vendor changes no bytes), because
# RISC-V Mach-O
# object writing only landed upstream in 2026 (llvm/llvm-project #177446
# merged 2026-01-26, #178263 merged 2026-02-02). The riscv64 Mach-O container
# is therefore written by this tree's own ELF-to-Mach-O converter, fed the
# objects this gate proves; LLVM is never invoked for that container.
#
# The RISC-V-capable compiler is looked for, in this order: $HOST_LLVM/
# bin/clang, ~/.cache/graphyx/*/bin/clang, build/toolchain/*/bin/clang,
# /opt/homebrew/opt/llvm/bin/clang, /usr/local/opt/llvm/bin/clang.

set -uo pipefail

root=$(CDPATH="" cd -- "$(dirname -- "$0")/../.." && pwd) || exit 1
cc=${CC:-clang}
require_riscv64=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --require-riscv64) require_riscv64=1 ;;
        --allow-missing-backend)
            # Older spelling: skipping riscv64 when no compiler can do it is
            # now the default, so this is accepted and changes nothing.
            ;;
        *)
            echo "error: unknown argument: $1" >&2
            echo "usage: $0 [--require-riscv64]" >&2
            exit 2
            ;;
    esac
    shift
done

if ! command -v "$cc" >/dev/null 2>&1; then
    echo "error: compiler '$cc' (CC) was not found." >&2
    exit 1
fi

objdir=$(mktemp -d) || exit 1
trap 'rm -rf "$objdir"' EXIT

# read_hex <file> <bytes>: that many leading bytes as lowercase hex, on one
# line. od wraps at 16 bytes per line, so the newlines have to go: reading it
# with `read -a` would otherwise see only the first 16.
read_hex() {
    od -An -tx1 -N"$2" -- "$1" 2>/dev/null | tr -d ' \n'
}

# macho_cputype <object>: the cputype of a little-endian Mach-O 64 object, or
# nothing when the file is not one. Read out of the file rather than trusted
# from the compiler's exit status.
macho_cputype() {
    local h

    h=$(read_hex "$1" 12) || return 1
    [ "${#h}" -eq 24 ] || return 1
    [ "${h:0:8}" = cffaedfe ] || return 1 # 0xfeedfacf, little-endian on disk
    printf '0x%s\n' "${h:14:2}${h:12:2}${h:10:2}${h:8:2}"
}

# elf_machine <object>: e_machine of a 64-bit little-endian ELF object, or
# nothing when the file is not one. 0xf3 is EM_RISCV.
elf_machine() {
    local h

    h=$(read_hex "$1" 20) || return 1
    [ "${#h}" -eq 40 ] || return 1
    [ "${h:0:8}" = 7f454c46 ] || return 1
    [ "${h:8:2}" = 02 ] || return 1 # ELFCLASS64
    [ "${h:10:2}" = 01 ] || return 1 # little-endian
    printf '0x%x\n' "$((16#${h:36:2} | 16#${h:38:2} << 8))"
}

# probes <compiler> <triple> <cputype>: true only when that compiler writes a
# Mach-O object for the triple with the cputype asked for. A compiler that
# exits 0 having written ELF is not usable here.
probes() {
    local out=$objdir/probe.o got

    rm -f "$out"
    printf 'int arch_probe;\n' |
        "$1" -target "$2" -x c -c - -o "$out" >/dev/null 2>&1 || return 1
    got=$(macho_cputype "$out") || return 1
    [ "$got" = "$3" ]
}

# probes_riscv <compiler>: true only when that compiler has the RISC-V backend
# and writes a bare-metal riscv64 ELF object for it. The Mach-O container is
# not asked for here; see the header.
probes_riscv() {
    local out=$objdir/probe-riscv64.o got

    rm -f "$out"
    printf 'int arch_probe;\n' |
        "$1" -target riscv64-graphyx-elf -x c -c - -o "$out" >/dev/null 2>&1 || return 1
    got=$(elf_machine "$out") || return 1
    [ "$got" = 0xf3 ]
}

# check_macho <object> <arch> <cputype> <label>: report one object the way the
# link would see it, and fail with the reason rather than a summary.
check_macho() {
    local obj=$1 arch=$2 want=$3 label=$4 got

    if got=$(macho_cputype "$obj"); then
        if [ "$got" != "$want" ]; then
            echo "error: $label: Mach-O cputype $got, expected $want for $arch" >&2
            return 1
        fi
    elif [ "$(od -An -tx1 -N4 -- "$obj" 2>/dev/null | tr -d ' \n')" = 7f454c46 ]; then
        echo "error: $label: the compiler wrote ELF for $arch, not Mach-O" >&2
        return 1
    else
        echo "error: $label: not a little-endian Mach-O 64 object" >&2
        return 1
    fi
    printf 'mach-o ok: %s %s\n' "$arch" "$label"
}

# check_riscv <object> <label>: report one riscv64 object the way the container
# writer will consume it, and fail with the reason rather than a summary.
check_riscv() {
    local obj=$1 label=$2 got

    if got=$(elf_machine "$obj"); then
        if [ "$got" != 0xf3 ]; then
            echo "error: $label: ELF e_machine $got, expected 0xf3 for riscv64" >&2
            return 1
        fi
    elif [ "$(od -An -tx1 -N4 -- "$obj" 2>/dev/null | tr -d ' \n')" = 7f454c46 ]; then
        echo "error: $label: not a 64-bit little-endian ELF object" >&2
        return 1
    else
        echo "error: $label: not an ELF object" >&2
        return 1
    fi
    printf 'riscv-isa ok: %s\n' "$label"
}

# resource_include <compiler>: the compiler's own freestanding headers, which
# is what -nostdinc leaves visible beside the seam.
resource_include() {
    local rd

    rd=$("$1" -print-resource-dir 2>/dev/null) || return 1
    [ -n "$rd" ] || return 1
    printf '%s/include\n' "$rd"
}

seam=(-I"$root/Manifests/libSystem/include"
    -I"$root/Manifests/CoreFoundation/include"
    -I"$root/Frameworks/CoreGraphics/include"
    -I"$root/Frameworks/CoreText/include")
# -fno-stack-protector: the stack protector is a build option (forge turns it on
# for a shipped image), not something a source asks for, and the host's clang
# enables it by default on Darwin. Left on, the objects demand __stack_chk_fail
# and __stack_chk_guard purely because of the host's default flags, which would
# hide a real out-of-seam call in the noise. The link stage below is about what
# the sources ask for.
cflags=(-std=c11 -O1 -g -Wall -Wextra -Werror -fno-stack-protector)

shopt -s nullglob
sources=("$root"/Frameworks/*/src/*.c)
if [ "${#sources[@]}" -eq 0 ]; then
    echo "error: no Frameworks/*/src/*.c sources found under $root." >&2
    exit 1
fi

# arm64 and x86_64: real Mach-O objects from CC, read back by magic and cputype.
macho_triples=(arm64-graphyx-darwin x86_64-graphyx-darwin)
macho_cputypes=(0x0100000c 0x01000007)

if ! ccinc=$(resource_include "$cc"); then
    echo "error: '$cc -print-resource-dir' failed; CC must be a clang." >&2
    exit 1
fi

for i in "${!macho_triples[@]}"; do
    triple=${macho_triples[i]}
    arch=${triple%%-*}
    want=${macho_cputypes[i]}

    # Probe the triple with one trivial translation unit first: a toolchain that
    # cannot do it then reads as one clear failure instead of the same error
    # once per source file.
    if ! probes "$cc" "$triple" "$want"; then
        echo "error: $triple: '$cc' cannot produce $arch Mach-O:" >&2
        printf 'int arch_probe;\n' |
            "$cc" -target "$triple" -x c -c - -o "$objdir/probe-$triple.o" 2>&1 >&2
        exit 1
    fi

    for src in "${sources[@]}"; do
        framework=${src%/src/*}
        framework=${framework##*/}
        label="$framework/$(basename "$src")"
        obj="$objdir/$triple-$framework-$(basename "$src" .c).o"
        out=
        if ! out=$("$cc" "${cflags[@]}" -nostdinc -isystem "$ccinc" "${seam[@]}" \
            -target "$triple" -c -o "$obj" "$src" 2>&1); then
            # The compiler's own text for the first file that failed, verbatim.
            printf '%s\n' "$out" >&2
            echo "error: $label: compilation failed for $triple" >&2
            exit 1
        fi
        check_macho "$obj" "$arch" "$want" "$label" || exit 1
    done
done

# riscv64 (ADR-44): the ISA and the seam, at the object level the LLVM RISC-V
# backend produces. The Mach-O container is not asked of LLVM -- see the header.
rcc=$cc
rcc_note=
if ! probes_riscv "$rcc"; then
    for candidate in \
        ${HOST_LLVM:+"$HOST_LLVM/bin/clang"} \
        "$HOME"/.cache/graphyx/*/bin/clang \
        "$root"/build/toolchain/*/bin/clang \
        /opt/homebrew/opt/llvm/bin/clang \
        /usr/local/opt/llvm/bin/clang; do
        [ -x "$candidate" ] || continue
        if probes_riscv "$candidate"; then
            rcc=$candidate
            rcc_note="note: $cc has no RISC-V backend; using $rcc for riscv64"
            break
        fi
    done
fi

if ! probes_riscv "$rcc"; then
    if [ "$require_riscv64" -eq 1 ]; then
        echo "error: --require-riscv64: no compiler with the RISC-V backend was found." >&2
        exit 1
    fi
    riscv_ok=0
    echo "skip: riscv64 (no compiler with the RISC-V backend was found)"
else
    riscv_ok=1
    [ -n "$rcc_note" ] && printf '%s\n' "$rcc_note"
    if ! rccinc=$(resource_include "$rcc"); then
        echo "error: '$rcc -print-resource-dir' failed; it must be a clang." >&2
        exit 1
    fi
    for src in "${sources[@]}"; do
        framework=${src%/src/*}
        framework=${framework##*/}
        label="$framework/$(basename "$src")"
        obj="$objdir/riscv64-$framework-$(basename "$src" .c).o"
        out=
        # -march=rv64gc is the ISA *and* the floating-point ABI: without it the
        # objects are soft-float (lp64) while the objc4 substrate is lp64d, and
        # the two cannot be linked. That mismatch is invisible to a compile-only
        # gate and was found by the link stage below.
        if ! out=$("$rcc" "${cflags[@]}" -march=rv64gc -nostdinc \
            -isystem "$rccinc" "${seam[@]}" \
            -target riscv64-graphyx-elf -c -o "$obj" "$src" 2>&1); then
            printf '%s\n' "$out" >&2
            echo "error: $label: compilation failed for riscv64" >&2
            exit 1
        fi
        check_riscv "$obj" "$label" || exit 1
    done
    echo "note: riscv64 objects are ELF for the converter (ADR-44); no compiler" \
        "writes riscv64 Mach-O and LLVM is not asked to."
fi

# objc4 message-send substrates (lane B, cut B-A): assembled, not compiled, and
# read back the same way -- Mach-O cputype for arm64/x86_64, ELF e_machine for
# riscv64. The riscv64 file is ours alone (upstream objc4 has no riscv64
# messenger) and needs the preprocessor for <objc/isa.h>, so it is assembled
# with -x assembler-with-cpp and the LP64D ISA (-march=rv64gc); arm64/x86_64 use
# the ISA their triples name. Each object must also define and export the entry
# symbol the C runtime calls, read from the symbol table, because an assembler
# that silently dropped .globl would otherwise pass on the header alone.
# The probe the link test uses: it names objc_msgSend (so the link fails if the
# substrate does not define it) and supplies the slow-path symbols the substrate
# branches to, which the C runtime provides in a real program. Reference by
# address, not a call, because this is a symbol test, not a behaviour test
# (Tests/apps/objc-msgsend is the behaviour test).
# llvm-nm reads the objects: the symbol proof below and the link stage both use
# it, and nm, readelf and objdump are binutils (GPL, ADR-17), which this tree
# does not run.
llvm_nm=
for candidate in "$(command -v llvm-nm 2>/dev/null)" \
    "$(dirname -- "$rcc")/llvm-nm" "$(dirname -- "$cc")/llvm-nm" \
    "$HOME"/.cache/graphyx/*/bin/llvm-nm \
    /opt/homebrew/opt/llvm/bin/llvm-nm /usr/local/opt/llvm/bin/llvm-nm; do
    if [ -n "$candidate" ] && [ -x "$candidate" ]; then
        llvm_nm=$candidate
        break
    fi
done
if [ -z "$llvm_nm" ]; then
    echo "error: the symbol proof needs llvm-nm and found none on PATH, beside \$CC or" \
        "\$RCC, under ~/.cache/graphyx or in a Homebrew LLVM. A gate that cannot run" \
        "must fail, not pass." >&2
    exit 1
fi

asm_probe="$objdir/asm-probe.c"
{
    echo '/* generated by Tools/ci/check-arch.sh; not a source file */'
    echo 'void *objc_msgSend_uncached(void) { return 0; }'
    echo 'void *objc_msgSend_stret_uncached(void) { return 0; }'
    echo 'extern void *objc_msgSend(void);'
    echo 'void *asm_probe_function(void) { return (void *)objc_msgSend; }'
} >"$asm_probe"

asm_sources=("$root"/Manifests/objc4/asm/*.s)
asm_ok=0
for src in "${asm_sources[@]}"; do
    label="objc4/asm/$(basename "$src")"
    base=$(basename "$src" .s)
    case $base in
    objc-msg-arm64)   triple=${macho_triples[0]}; arch=arm64;   want=${macho_cputypes[0]}; sym=objc_msgSend; container=macho ;;
    objc-msg-x86_64)  triple=${macho_triples[1]}; arch=x86_64;  want=${macho_cputypes[1]}; sym=objc_msgSend; container=macho ;;
    objc-msg-riscv64) triple=riscv64-graphyx-elf; arch=riscv64; want=;           sym=objc_msgSend; container=elf ;;
    esac
    asm_cc=$cc
    [ "$container" = elf ] && asm_cc=$rcc
    extra=()
    link_extra=()
    if [ "$container" = elf ]; then
        extra+=(-march=rv64gc)
        # The relocatable link needs LLVM's ELF linker: the host ld64 cannot read
        # an ELF object. clang finds ld.lld beside itself, as stage 1 installs it.
        link_extra+=(-fuse-ld=lld)
    fi
    obj="$objdir/asm-$base.o"
    out=
    if ! out=$("$asm_cc" -x assembler-with-cpp -I"$root/Manifests/objc4/include" \
        "${extra[@]+"${extra[@]}"}" -target "$triple" -c -o "$obj" "$src" 2>&1); then
        printf '%s\n' "$out" >&2
        echo "error: $label: assembly failed for $triple" >&2
        exit 1
    fi
    if [ "$container" = macho ]; then
        check_macho "$obj" "$arch" "$want" "$label" || exit 1
    else
        check_riscv "$obj" "$label" || exit 1
    fi
    # The symbol proof asks the object, not the source: llvm-nm for Mach-O,
    # because ld64.lld does not implement -r and would ask for a main instead;
    # a relocatable link for ELF, which ld.lld does implement. Either way $sym
    # must be global and defined, and a failure names the reason.
    probe_obj="$objdir/asm-probe-$arch.o"
    if [ "$container" = macho ]; then
        if ! out=$("$llvm_nm" -g --defined-only "$obj" 2>&1) ||
            ! printf '%s\n' "$out" | grep -qE "(^|[[:space:]])T _$sym\$"; then
            printf '%s\n' "$out" >&2
            echo "error: $label: the object does not define _$sym as global text" >&2
            exit 1
        fi
    else
        if ! out=$("$asm_cc" "${extra[@]+"${extra[@]}"}" -target "$triple" \
            -ffreestanding -c -o "$probe_obj" "$asm_probe" 2>&1); then
            printf '%s\n' "$out" >&2
            echo "error: $label: could not compile the link probe for $triple" >&2
            exit 1
        fi
        if ! out=$("$asm_cc" "${extra[@]+"${extra[@]}"}" "${link_extra[@]+"${link_extra[@]}"}" \
            -target "$triple" -r -nostdlib \
            -o "$objdir/asm-linked-$arch.o" "$obj" "$probe_obj" 2>&1); then
            printf '%s\n' "$out" >&2
            echo "error: $label: the link probe cannot resolve $sym from the object" >&2
            exit 1
        fi
    fi
    if [ "$container" = macho ]; then
        echo "asm ok: $arch $label ($sym defined, global text in the symbol table)"
    else
        echo "asm ok: $arch $label ($sym defined, link probe resolved)"
    fi
    asm_ok=$((asm_ok + 1))
done
if [ "${#asm_sources[@]}" -ne 3 ]; then
    echo "error: expected 3 Manifests/objc4/asm/*.s substrates, found ${#asm_sources[@]}." >&2
    exit 1
fi

# Link stage. Compiling proves a source reads the seam; linking proves it asks
# the seam for nothing else. Every object an architecture produced -- each
# framework source and the objc4 substrate -- is resolved against a stub that
# stands in for S13, and whatever is still undefined afterwards must be a
# framework cross-reference, because the frameworks ship together and may call
# each other. ELF is relocatable-linked; Mach-O is read as objects, because
# ld64.lld has no -r and prompts for a main instead. llvm-nm reads the result.
echo "link stage: llvm-nm is $llvm_nm"
# Every definition here answers a demand the compiled objects actually make:
# the S13 functions are the ones surface.h names, and the objc4 slow paths are
# what the message-send substrate jumps into on a cache miss (the fast path is
# the substrate's own). __sincos_stret is emitted by the compiler, not written
# by a source: clang fuses sin(x) and cos(x) over one argument into it on every
# Darwin target, and surface.h records that S13 has to provide it.
seam_stub="$objdir/seam-stub.c"
cat >"$seam_stub" <<'EOF'
/* Generated by Tools/ci/check-arch.sh for the link stage; not a source file. */
#include <System/surface.h>

void *malloc(size_t size) { (void)size; return 0; }
void *calloc(size_t count, size_t size) { (void)count; (void)size; return 0; }
void *realloc(void *ptr, size_t size) { (void)ptr; (void)size; return 0; }
void free(void *ptr) { (void)ptr; }
void *memcpy(void *dst, const void *src, size_t n) { (void)src; (void)n; return dst; }
void *memmove(void *dst, const void *src, size_t n) { (void)src; (void)n; return dst; }
size_t strlen(const char *s) { (void)s; return 0; }
char *strcpy(char *dst, const char *src) { (void)src; return dst; }
char *strncpy(char *dst, const char *src, size_t n) { (void)src; (void)n; return dst; }
double fabs(double x) { return x; }
double floor(double x) { return x; }
double ceil(double x) { return x; }
double sqrt(double x) { return x; }
double cos(double x) { return x; }
double sin(double x) { return x; }

struct sincos_stret { double sine; double cosine; };
struct sincos_stret __sincos_stret(double x)
{
    struct sincos_stret r;
    r.sine = x;
    r.cosine = x;
    return r;
}

void *objc_msgSend_uncached(void);
void *objc_msgSend_stret_uncached(void);
void *objc_msgSend_uncached(void) { return 0; }
void *objc_msgSend_stret_uncached(void) { return 0; }
EOF

# is_cross_ref <symbol>: true for the framework symbols a framework may demand.
# The names are spelled as each object kind spells them: Mach-O prefixes with an
# underscore, ELF does not.
is_cross_ref() {
    case $1 in
    _CF* | _CG* | _CT* | _NS* | CF* | CG* | CT* | NS*) return 0 ;;
    esac
    return 1
}

link_ok=0
for arch in arm64 x86_64 riscv64; do
    if [ "$arch" = riscv64 ] && [ "$riscv_ok" -eq 0 ]; then
        continue
    fi
    case $arch in
    arm64) triple=arm64-graphyx-darwin; objprefix=$triple; lcc=$cc ;;
    x86_64) triple=x86_64-graphyx-darwin; objprefix=$triple; lcc=$cc ;;
    riscv64) triple=riscv64-graphyx-elf; objprefix=riscv64; lcc=$rcc ;;
    esac
    lcompile=()
    llink=()
    if [ "$arch" = riscv64 ]; then
        lcompile+=(-march=rv64gc)
        llink+=(-march=rv64gc -fuse-ld=lld)
    fi
    objs=()
    for o in "$objdir/$objprefix"-*.o; do
        objs+=("$o")
    done
    asm_obj="$objdir/asm-objc-msg-$arch.o"
    if [ ! -f "$asm_obj" ]; then
        echo "error: $arch: the objc4 substrate object $asm_obj is missing" >&2
        exit 1
    fi
    objs+=("$asm_obj")
    # The glob above must have found a framework object of every framework:
    # with the substrate added, anything less than one per framework source is
    # a hole in the link, not a pass.
    if [ "${#objs[@]}" -lt "$((${#sources[@]} + 1))" ]; then
        echo "error: $arch: ${#objs[@]} objects for ${#sources[@]} framework sources;" \
            "the compile loop left a hole" >&2
        exit 1
    fi
    stub_obj="$objdir/seam-stub-$arch.o"
    if ! out=$("$lcc" "${cflags[@]}" "${lcompile[@]+"${lcompile[@]}"}" \
        -target "$triple" -I "$root/Manifests/libSystem/include" \
        -c -o "$stub_obj" "$seam_stub" 2>&1); then
        printf '%s\n' "$out" >&2
        echo "error: $arch: the seam stub does not compile for $triple" >&2
        exit 1
    fi
    linked="$objdir/linked-$arch.o"
    if [ "$container" = macho ]; then
        # ld64.lld has no -r, so the definitions and the demands are read from
        # the objects themselves: their union is what the relocatable link would
        # have made, and a demand a definition answers is not undefined.
        if ! defs=$("$llvm_nm" -g --defined-only -j "${objs[@]}" "$stub_obj" 2>&1); then
            printf '%s\n' "$defs" >&2
            echo "error: $arch: llvm-nm could not read the objects" >&2
            exit 1
        fi
        if ! undef=$("$llvm_nm" -u -j "${objs[@]}" 2>&1); then
            printf '%s\n' "$undef" >&2
            echo "error: $arch: llvm-nm could not read the objects" >&2
            exit 1
        fi
        undef=$(printf '%s\n' "$undef" | sort -u |
            grep -vxF -f <(printf '%s\n' "$defs") || true)
    else
        if ! out=$("$lcc" "${llink[@]+"${llink[@]}"}" "${lcompile[@]+"${lcompile[@]}"}" \
            -target "$triple" -r -nostdlib -o "$linked" "${objs[@]}" "$stub_obj" 2>&1); then
            printf '%s\n' "$out" >&2
            echo "error: $arch: the framework objects and the substrate do not link" \
                "together for $triple" >&2
            exit 1
        fi
        if ! undef=$("$llvm_nm" -u -j "$linked" 2>&1); then
            printf '%s\n' "$undef" >&2
            echo "error: $arch: llvm-nm could not read $linked" >&2
            exit 1
        fi
    fi
    leaks=
    n_undef=0
    while IFS= read -r sym; do
        [ -n "$sym" ] || continue
        n_undef=$((n_undef + 1))
        is_cross_ref "$sym" || leaks="$leaks $sym"
    done <<<"$undef"
    if [ -n "$leaks" ]; then
        echo "error: $arch: seamed objects demand symbols the seam does not name:$leaks" >&2
        echo "       add them to Manifests/libSystem/include/System/surface.h in the" \
            "same change, or stop calling them." >&2
        exit 1
    fi
    echo "link ok: $arch (${#objs[@]} objects + seam stub, $n_undef undefined," \
        "all framework cross-references)"
    link_ok=$((link_ok + 1))
done
if [ "$link_ok" -lt 2 ]; then
    echo "error: link stage ran for $link_ok architectures, expected at least 2" >&2
    exit 1
fi
echo "link stage: $link_ok architectures, nothing outside the seam"


# (Kernel/xnu, the mig sources) and recorded measurements are not scanned: they are
# Apple's own text or history, not our build commands.
hits=$(grep -rnE '[[:alnum:]]+-apple-(darwin|macos)' \
    Tools Tests Boot Foundation Frameworks \
    --include='*.sh' --include='*.rs' --include='*.c' --include='*.h' \
    --include='*.toml' --include='*.patch' 2>/dev/null || true)
if [ -n "$hits" ]; then
    printf '%s\n' "$hits" >&2
    echo "error: first-party code names the apple vendor in a triple (ADR-45)" >&2
    exit 1
fi
echo "vendor policy: no apple vendor in first-party code (ADR-45)"

echo "arch gate: OK"
