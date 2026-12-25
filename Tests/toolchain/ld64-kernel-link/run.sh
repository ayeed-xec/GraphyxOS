#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The stage-1 Apple ld64 (Tools/toolchain/ld64.sh, ADR-04) against the flag
# families of xnu's kernel link. kernel.c is linked for x86_64 and for arm64e
# through the clang++ driver, the way xnu's LD variable does it
# (makedefs/MakeInc.def: LD = $(KC++) -nostdlib), with the flags of
# LDFLAGS_KERNEL_GEN, LDFLAGS_KERNEL_RELEASEX86_64, LDFLAGS_KERNEL_GENARM64,
# LDFLAGS_KERNEL_SEGARM64 and LDFLAGS_KERNEL_ONLY, and the output is read back
# with llvm-objdump and llvm-nm. xnu builds its arm64 kernel only as arm64e
# (MakeInc.def: ARCH_FLAGS_ARM64 = -arch arm64e; -kernel and
# -add_split_seg_info come only from LDFLAGS_KERNEL_ONLY_SUBARCH_arm64e), so
# that is the architecture linked here. Boot/loader takes the entry point from
# LC_UNIXTHREAD and maps each segment at its vmaddr, so those are what the
# checks hold; for arm64e also the PAC subtype and the kernel-format chained
# fixups (LC_DYLD_CHAINED_FIXUPS) the loader has to apply, decoded word by
# word. The run also covers what the kernel build asks of the other Mach-O
# tools: -r, the cctools archiver and strip, and llvm-nm.
#
# Every check that can fail is counted; the last line is the count
# (test.toml's expect).

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/toolchain/ld64-kernel-link
base=${BUILD_DIR:-$root/.scratch}/ld64-kernel-link
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX")

pass=0
fail=0
ok() {
    pass=$((pass + 1))
}
bad() {
    fail=$((fail + 1))
    echo "FAIL: $*" >&2
}
# check <description> <command...>: one counted check
check() {
    local what=$1
    shift
    if "$@"; then ok; else bad "$what"; fi
}

for tool in clang clang++ llvm-objdump llvm-nm llvm-strip llvm-ar; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "ld64-kernel-link: $tool is not on PATH" >&2
        exit 1
    }
done

# The entry is built on first use and found by its key afterwards.
if ! bash "$root/Tools/toolchain/ld64.sh" >"$work/ld64.log" 2>&1; then
    cat "$work/ld64.log" >&2
    echo "ld64-kernel-link: Tools/toolchain/ld64.sh failed" >&2
    exit 1
fi
bin=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin)
LD64=$bin/ld64
ARCHIVER=$bin/cctools-libtool
STRIP=$bin/cctools-strip

# ---- reading llvm-objdump --macho --private-headers -------------------------

# seg_field <dump> <segment> <field>: the value of <field> (vmaddr, vmsize,
# initprot, ...) in the LC_SEGMENT_64 of <segment>; empty if there is none.
seg_field() {
    local dump=$1 seg=$2 field=$3 key value rest in=0
    while read -r key value rest; do
        case $key in
            cmd) in=0 ;;
            segname) if [ "$in" -eq 0 ] && [ "$value" = "$seg" ]; then in=1; fi ;;
            sectname | Section) [ "$in" -ne 1 ] || in=2 ;;
            "$field")
                if [ "$in" -eq 1 ]; then
                    printf '%s\n' "$value"
                    return 0
                fi
                ;;
        esac
    done <"$dump"
    return 0
}

# sect_field <dump> <segment> <section> <field>: a field of one section.
sect_field() {
    local dump=$1 seg=$2 sect=$3 field=$4 key value rest name="" in=0
    while read -r key value rest; do
        case $key in
            sectname)
                name=$value
                in=0
                ;;
            segname) if [ "$name" = "$sect" ] && [ "$value" = "$seg" ]; then in=1; fi ;;
            cmd) in=0 name="" ;;
            "$field")
                if [ "$in" -eq 1 ]; then
                    printf '%s\n' "$value"
                    return 0
                fi
                ;;
        esac
    done <"$dump"
    return 0
}

has_cmd() {
    grep -qE "^ *cmd $2\$" "$1"
}

# symbol_address <nm-output> <symbol>
symbol_address() {
    local addr name
    while read -r addr _ name; do
        if [ "$name" = "$2" ]; then
            printf '%s\n' "$addr"
            return 0
        fi
    done <"$1"
    return 0
}

# as_number <hex-or-decimal>: llvm-objdump prints vmaddr as 0x..., llvm-nm
# without the prefix.
same_address() {
    local a=${1#0x} b=${2#0x}
    [ -n "$a" ] && [ -n "$b" ] && [ "$((16#$a))" -eq "$((16#$b))" ]
}

# word_at <image> <dump> <segment> <section> <address>: the 64-bit
# little-endian word at <address> of the image, as hex; empty if the section
# is missing.
word_at() {
    local image=$1 dump=$2 addr=${5#0x} saddr soff
    saddr=$(sect_field "$dump" "$3" "$4" addr)
    soff=$(sect_field "$dump" "$3" "$4" offset)
    if [ -z "$saddr" ] || [ -z "$soff" ] || [ -z "$addr" ]; then
        return 0
    fi
    od -An -v -tx8 -j "$((soff + 16#$addr - 16#${saddr#0x}))" -N 8 "$image" | tr -d ' \n'
}

below() {
    local a=${1#0x} b=${2#0x}
    [ -n "$a" ] && [ -n "$b" ] && [ "$((16#${a: -12}))" -lt "$((16#${b: -12}))" ]
}

# ---- inputs -----------------------------------------------------------------

printf '_target_function _alias_function\n' >"$work/all-alias.exp"
printf '__start\n_target_function\n_alias_function\n_hib_restore\n' >"$work/all-kpi.exp"
printf '<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0"><dict/></plist>\n' >"$work/symbolsets.plist"
plist_size=$(wc -c <"$work/symbolsets.plist")

# compile <arch> <source> <object> [flags]: a kernel-mode object, Mach-O (not
# bitcode), as xnu builds with BUILD_LTO=0.
compile() {
    local arch=$1 src=$2 obj=$3
    shift 3
    clang --target="$arch-graphyx-macosx" -mmacosx-version-min=26.0 -mkernel -ffreestanding \
        -nostdlibinc -O1 -Wall -Wextra -Werror "$@" -c "$src" -o "$obj"
}

# The flags every kernel link gets (LDFLAGS_KERNEL_GEN), then the ones only
# the kernel itself gets (LDFLAGS_KERNEL_ONLY). The driver is given the linker
# by path: without --ld-path it would look up the host's linker by name.
# shellcheck disable=SC2054  # the commas are the ones -Wl, passes to the linker
gen_flags=(-nostdlib -fapple-kext -Wl,-e,__start
    -Wl,-sectalign,__TEXT,__text,0x1000 -Wl,-sectalign,__DATA,__common,0x1000
    -Wl,-sectalign,__DATA,__bss,0x1000
    -Wl,-sectcreate,__PRELINK_TEXT,__text,/dev/null -Wl,-segprot,__PRELINK_TEXT,r-x,r-x
    -Wl,-sectcreate,__PRELINK_INFO,__info,/dev/null
    -Wl,-pagezero_size,0x0 -Wl,-version_load_command -Wl,-function_starts -Wl,-headerpad,152)
# shellcheck disable=SC2054  # the commas are the ones -Wl, passes to the linker
only_flags=(-Wl,-add_split_seg_info -Wl,-kernel
    "-Wl,-alias_list,$work/all-alias.exp"
    "-Wl,-sectcreate,__LINKINFO,__symbolsets,$work/symbolsets.plist" -Wl,-segprot,__LINKINFO,r--,r--)

# -Z: ld64 searches no directory of its own for libraries and frameworks,
# only the -L ones. Its defaults are /usr/lib, /usr/local/lib and
# /System/Library/Frameworks of the build host.
driver() {
    local arch=$1
    shift
    clang++ --target="$arch-graphyx-macosx" -nostdlib "--ld-path=$LD64" -Wl,-Z "$@"
}

# ---- the driver runs this linker and no other -------------------------------

driver x86_64 -### "${gen_flags[@]}" -arch x86_64 -mmacosx-version-min=26.0 "${only_flags[@]}" \
    "$work/none.o" -o "$work/none" >"$work/driver.txt" 2>&1
linker_line=$(grep -F '"-kernel"' "$work/driver.txt" || true)
case $linker_line in
    " \"$LD64\" "*) ok ;;
    *) bad "the clang++ driver does not run $LD64: $linker_line" ;;
esac
# -fapple-kext makes the driver ask for a static link before anything else.
case $linker_line in
    *'"-static"'*) ok ;;
    *) bad "the driver passes no -static to a -fapple-kext link" ;;
esac
# A --ld-path that names no program stops the driver: it does not go on to
# look a linker up by name, which on a Linux host would find the GNU one.
code=0
clang++ --target=x86_64-graphyx-macosx -nostdlib "--ld-path=$work/no-such-linker" -Wl,-Z \
    -r "$work/none.o" -o "$work/no-such-linker.out" >"$work/no-such-linker.log" 2>&1 || code=$?
check "a missing --ld-path program is an error (exit $code)" [ "$code" -ne 0 ]
if grep -q -F "invalid linker name in argument '--ld-path=$work/no-such-linker'" "$work/no-such-linker.log" &&
    [ ! -e "$work/no-such-linker.out" ]; then
    ok
else
    bad "the driver did not refuse a missing --ld-path program: $(cat "$work/no-such-linker.log")"
fi

# ---- x86_64 -----------------------------------------------------------------

HIB_BASE=0xffffff8000100000
TEXT_BASE=0xffffff8000200000
compile x86_64 "$here/kernel.c" "$work/kernel.x86_64.o" || bad "kernel.c does not compile for x86_64"
compile x86_64 "$here/second.c" "$work/second.x86_64.o" || bad "second.c does not compile for x86_64"
# shellcheck disable=SC2054  # the commas are the ones -Wl, passes to the linker
x86_flags=(-arch x86_64 -Wl,-pie "-Wl,-segaddr,__HIB,$HIB_BASE" "-Wl,-image_base,$TEXT_BASE"
    -Wl,-seg_page_size,__TEXT,0x200000
    -Wl,-sectalign,__HIB,__data,0x1000 -Wl,-sectalign,__HIB,__text,0x1000
    -Wl,-sectalign,__DATA,__percpu,0x1000
    -Wl,-rename_section,__DATA,__const,__DATA_CONST,__const -Wl,-segprot,__DATA_CONST,r--,r--
    -Wl,-rename_section,__KLD,__const,__KLDDATA,__const
    -Wl,-rename_section,__KLD,__cstring,__KLDDATA,__cstring
    -Wl,-segprot,__KLDDATA,rw-,rw- -Wl,-segprot,__KLD,r-x,r-x -Wl,-no_zero_fill_sections
    -mmacosx-version-min=26.0)
printf '%s\n%s\n' "$work/kernel.x86_64.o" "$work/second.x86_64.o" >"$work/link.x86_64.filelist"
if driver x86_64 "${gen_flags[@]}" "${x86_flags[@]}" "${only_flags[@]}" \
    -filelist "$work/link.x86_64.filelist" -o "$work/kernel.x86_64" >"$work/link.x86_64.log" 2>&1; then
    ok
else
    bad "the x86_64 kernel link failed: $(cat "$work/link.x86_64.log")"
fi
k=$work/kernel.x86_64
llvm-objdump --macho --private-headers "$k" >"$k.dump" 2>&1 || true
llvm-nm "$k" >"$k.nm" 2>/dev/null || true

check "x86_64: filetype is not EXECUTE" grep -qE '^ *MH_MAGIC_64 +X86_64 +ALL +0x00 +EXECUTE ' "$k.dump"
check "x86_64: no LC_UNIXTHREAD" has_cmd "$k.dump" LC_UNIXTHREAD
if has_cmd "$k.dump" LC_MAIN || has_cmd "$k.dump" LC_LOAD_DYLINKER || has_cmd "$k.dump" LC_LOAD_DYLIB; then
    bad "x86_64: a static kernel image has LC_MAIN or a dyld command"
else
    ok
fi
rip=$(grep -oE 'rip 0x[0-9a-f]+' "$k.dump" || true)
check "x86_64: LC_UNIXTHREAD rip ${rip#rip } is not __start" \
    same_address "${rip#rip }" "$(symbol_address "$k.nm" __start)"
check "x86_64: __HIB is not at $HIB_BASE" same_address "$(seg_field "$k.dump" __HIB vmaddr)" "$HIB_BASE"
check "x86_64: __TEXT is not at $TEXT_BASE" same_address "$(seg_field "$k.dump" __TEXT vmaddr)" "$TEXT_BASE"
# -seg_page_size __TEXT 0x200000: the segment after __TEXT starts on a 2 MB
# boundary.
text_size=$(seg_field "$k.dump" __TEXT vmsize)
check "x86_64: __TEXT vmsize $text_size is not a multiple of 2 MB" [ "$((text_size % 0x200000))" -eq 0 ]
check "x86_64: __HIB,__text is not page aligned" [ "$(sect_field "$k.dump" __HIB __text align)" = "2^12" ]
check "x86_64: __DATA,__const was not renamed into __DATA_CONST" \
    [ -n "$(sect_field "$k.dump" __DATA_CONST __const addr)" ]
check "x86_64: __DATA_CONST is not r--" [ "$(seg_field "$k.dump" __DATA_CONST initprot)" = "r--" ]
check "x86_64: __KLD,__const was not renamed into __KLDDATA" \
    [ -n "$(sect_field "$k.dump" __KLDDATA __const addr)" ]
check "x86_64: __KLD is not r-x" [ "$(seg_field "$k.dump" __KLD initprot)" = "r-x" ]
check "x86_64: no __LASTDATA_CONST segment" [ -n "$(seg_field "$k.dump" __LASTDATA_CONST vmaddr)" ]
check "x86_64: __LINKINFO,__symbolsets does not hold the plist" \
    [ "$(($(sect_field "$k.dump" __LINKINFO __symbolsets size)))" -eq "$plist_size" ]
check "x86_64: no __PRELINK_INFO,__info section" [ -n "$(sect_field "$k.dump" __PRELINK_INFO __info addr)" ]
check "x86_64: -alias_list defined no _alias_function at _target_function" \
    same_address "$(symbol_address "$k.nm" _alias_function)" "$(symbol_address "$k.nm" _target_function)"
check "x86_64: no LC_SEGMENT_SPLIT_INFO" has_cmd "$k.dump" LC_SEGMENT_SPLIT_INFO
check "x86_64: no LC_FUNCTION_STARTS" has_cmd "$k.dump" LC_FUNCTION_STARTS
if has_cmd "$k.dump" LC_BUILD_VERSION || has_cmd "$k.dump" LC_VERSION_MIN_MACOSX; then
    ok
else
    bad "x86_64: -version_load_command wrote no version command"
fi
check "x86_64: the image has undefined symbols" grep -q 'NOUNDEFS' "$k.dump"

# The link printed nothing: with -Z and a deployment target there is no
# warning to read past in the kernel build's log.
check "x86_64: the link printed: $(cat "$work/link.x86_64.log")" [ ! -s "$work/link.x86_64.log" ]

# What the build does to the image afterwards: STRIP $(STRIP_FLAGS) in -o out
# (makedefs/MakeInc.kernel; -S -x for RELEASE) and NM -gj (config/Makefile).
if "$STRIP" -S -x "$k" -o "$k.stripped" 2>"$k.strip.err"; then ok; else bad "cctools strip -S -x failed: $(cat "$k.strip.err")"; fi
llvm-objdump --macho --private-headers "$k.stripped" >"$k.stripped.dump" 2>&1 || true
check "x86_64: the stripped image lost LC_UNIXTHREAD" has_cmd "$k.stripped.dump" LC_UNIXTHREAD
check "x86_64: stripping moved __HIB" same_address "$(seg_field "$k.stripped.dump" __HIB vmaddr)" "$HIB_BASE"
# Why the entry carries cctools' strip: llvm-strip stops at LC_SEGMENT_SPLIT_INFO,
# which -add_split_seg_info puts into every kernel. When this check fails,
# llvm-strip has learnt it and cctools-strip can leave the entry.
code=0
llvm-strip -S -x "$k" -o "$k.llvm-stripped" 2>"$k.llvm-strip.err" || code=$?
if [ "$code" -ne 0 ] && grep -q 'shared library is not yet supported' "$k.llvm-strip.err"; then
    ok
else
    bad "llvm-strip now strips a kernel image (exit $code); drop cctools' strip from Tools/toolchain/ld64/build.sh"
fi
llvm-nm -gj "$k" >"$k.allsymbols" 2>/dev/null || true
check "x86_64: llvm-nm -gj does not list _alias_function" grep -qx '_alias_function' "$k.allsymbols"

# ---- arm64e -----------------------------------------------------------------

PLK_BASE=0xfffffe0004004000
LINK_BASE=0xfffffe0007004000
ORDER=__TEXT:__DATA_CONST:__DATA_SPTM:__LINKEDIT:__TEXT_EXEC:__TEXT_BOOT_EXEC:__KLD:__PPLTEXT:__PPLTRAMP:__PPLDATA_CONST:__LASTDATA_CONST:__LAST:__PPLDATA:__KLDDATA:__DATA:__HIBDATA:__BOOTDATA
compile arm64e "$here/kernel.c" "$work/kernel.arm64.o" || bad "kernel.c does not compile for arm64e"
compile arm64e "$here/second.c" "$work/second.arm64.o" || bad "second.c does not compile for arm64e"
# The objects are arm64e, and the function pointer in kernel.c is a signed one
# (ARM64_RELOC_AUTHENTICATED_POINTER, type 11): the compiler signs code
# pointers for this architecture without being asked.
llvm-objdump --macho --private-headers "$work/kernel.arm64.o" >"$work/kernel.arm64.o.dump" 2>&1 || true
check "arm64e: the object is not ARM64 E PAC00" \
    grep -qE '^ *MH_MAGIC_64 +ARM64 +E +PAC00 +OBJECT ' "$work/kernel.arm64.o.dump"
llvm-objdump --macho -r "$work/kernel.arm64.o" >"$work/kernel.arm64.o.relocs" 2>&1 || true
check "arm64e: no authenticated-pointer relocation for _signed_function_pointer" \
    grep -qE ' 11 .* _target_function$' "$work/kernel.arm64.o.relocs"
# shellcheck disable=SC2054  # the commas are the ones -Wl, passes to the linker
arm_flags=(-arch arm64e -Wl,-pie -Wl,-static "-Wl,-segaddr,__PRELINK_TEXT,$PLK_BASE" "-Wl,-image_base,$LINK_BASE"
    -Wl,-rename_section,__HIB,__text,__TEXT_EXEC,__hib_text
    -Wl,-rename_section,__HIB,__const,__DATA_CONST,__hib_const
    -Wl,-rename_segment,__HIB,__HIBDATA
    -Wl,-sectalign,__DATA,__const,0x4000 -Wl,-sectalign,__DATA,__percpu,0x4000
    -Wl,-sectalign,__DATA,__data,0x4000
    -Wl,-rename_section,__DATA,__mod_init_func,__DATA_CONST,__mod_init_func
    -Wl,-rename_section,__DATA,__const,__DATA_CONST,__const -Wl,-segprot,__DATA_CONST,r--,r--
    -Wl,-rename_section,__KLD,__const,__KLDDATA,__const
    -Wl,-segprot,__KLDDATA,rw-,rw- -Wl,-segprot,__KLD,r-x,r-x
    -Wl,-rename_section,__TEXT,__text,__TEXT_EXEC,__text
    -Wl,-rename_section,__TEXT,__stubs,__TEXT_EXEC,__stubs
    -Wl,-sectcreate,__PLK_TEXT_EXEC,__text,/dev/null -Wl,-sectcreate,__PRELINK_DATA,__data,/dev/null
    -Wl,-sectcreate,__PLK_DATA_CONST,__data,/dev/null -Wl,-sectcreate,__PLK_LINKEDIT,__data,/dev/null
    "-Wl,-segment_order,$ORDER"
    -Wl,-segprot,__TEXT,r--,r-- -Wl,-segprot,__TEXT_EXEC,r-x,r-x
    -Wl,-segprot,__LASTDATA_CONST,r--,r-- -Wl,-segprot,__LAST,r-x,r-x
    -mmacosx-version-min=26.0
    "-Wl,-exported_symbols_list,$work/all-kpi.exp")
printf '%s\n%s\n' "$work/kernel.arm64.o" "$work/second.arm64.o" >"$work/link.arm64.filelist"
if driver arm64e "${gen_flags[@]}" "${arm_flags[@]}" "${only_flags[@]}" \
    -filelist "$work/link.arm64.filelist" -o "$work/kernel.arm64" >"$work/link.arm64.log" 2>&1; then
    ok
else
    bad "the arm64e kernel link failed: $(cat "$work/link.arm64.log")"
fi
k=$work/kernel.arm64
llvm-objdump --macho --private-headers "$k" >"$k.dump" 2>&1 || true
llvm-nm "$k" >"$k.nm" 2>/dev/null || true
llvm-nm -gj "$k" >"$k.allsymbols" 2>/dev/null || true

check "arm64e: the image is not ARM64 E PAC00 EXECUTE" \
    grep -qE '^ *MH_MAGIC_64 +ARM64 +E +PAC00 +EXECUTE ' "$k.dump"
check "arm64e: no LC_UNIXTHREAD" has_cmd "$k.dump" LC_UNIXTHREAD
pc=$(grep -oE 'pc 0x[0-9a-f]+' "$k.dump" || true)
check "arm64e: LC_UNIXTHREAD pc ${pc#pc } is not __start" \
    same_address "${pc#pc }" "$(symbol_address "$k.nm" __start)"
check "arm64e: __TEXT is not at $LINK_BASE" same_address "$(seg_field "$k.dump" __TEXT vmaddr)" "$LINK_BASE"
check "arm64e: __PRELINK_TEXT is not at $PLK_BASE" \
    same_address "$(seg_field "$k.dump" __PRELINK_TEXT vmaddr)" "$PLK_BASE"
check "arm64e: __TEXT,__text was not renamed into __TEXT_EXEC" \
    [ -n "$(sect_field "$k.dump" __TEXT_EXEC __text addr)" ]
check "arm64e: __HIB was not renamed to __HIBDATA" [ -n "$(seg_field "$k.dump" __HIBDATA vmaddr)" ]
check "arm64e: __TEXT is not r--" [ "$(seg_field "$k.dump" __TEXT initprot)" = "r--" ]
# -segment_order: __TEXT, __DATA_CONST, __TEXT_EXEC, __KLD, __LASTDATA_CONST,
# __KLDDATA, __DATA, __HIBDATA in rising address order.
ordered=1
prev=""
for seg in __TEXT __DATA_CONST __TEXT_EXEC __KLD __LASTDATA_CONST __KLDDATA __DATA __HIBDATA; do
    addr=$(seg_field "$k.dump" "$seg" vmaddr)
    if [ -z "$addr" ]; then
        ordered=0
        echo "arm64e: no $seg segment" >&2
    elif [ -n "$prev" ] && ! below "$prev" "$addr"; then
        ordered=0
        echo "arm64e: $seg at $addr does not follow $prev" >&2
    fi
    prev=$addr
done
check "arm64e: the segments are not in -segment_order order" [ "$ordered" -eq 1 ]
check "arm64e: __DATA,__data is not 16K aligned" [ "$(sect_field "$k.dump" __DATA __data align)" = "2^14" ]
check "arm64e: an exported symbol is missing from llvm-nm -gj" grep -qx '_alias_function' "$k.allsymbols"
if grep -qx '_unexported_function' "$k.allsymbols"; then
    bad "arm64e: -exported_symbols_list left _unexported_function global"
else
    ok
fi
check "arm64e: no LC_SEGMENT_SPLIT_INFO" has_cmd "$k.dump" LC_SEGMENT_SPLIT_INFO
check "arm64e: the link printed: $(cat "$work/link.arm64.log")" [ ! -s "$work/link.arm64.log" ]

# The pointers in the image are chained fixups in the kernel format
# (DYLD_CHAINED_PTR_ARM64E_KERNEL, pointer format 7: every target is an
# offset from the start of __TEXT, the Mach header) with no imports: the
# boot loader applies them, there is no dyld.
check "arm64e: no LC_DYLD_CHAINED_FIXUPS" has_cmd "$k.dump" LC_DYLD_CHAINED_FIXUPS
llvm-objdump --macho --chained-fixups "$k" >"$k.fixups" 2>&1 || true
check "arm64e: the fixups are not DYLD_CHAINED_PTR_ARM64E_KERNEL" \
    grep -qE '^ *pointer_format = 7 \(DYLD_CHAINED_PTR_ARM64E_KERNEL\)$' "$k.fixups"
check "arm64e: the chained fixups import a symbol" grep -qE '^ *imports_count += 0$' "$k.fixups"
# _data_const holds &_hib_data: a plain rebase (auth 0, bind 0, 43-bit target).
word=$(word_at "$k" "$k.dump" __DATA_CONST __const "$(symbol_address "$k.nm" _data_const)")
value=$((16#${word:-0}))
target=$(symbol_address "$k.nm" _hib_data)
want=$((16#${target:-0} - LINK_BASE))
if [ -n "$word" ] && [ $(((value >> 63) & 1)) -eq 0 ] && [ $(((value >> 62) & 1)) -eq 0 ] &&
    [ $((value & 0x7ffffffffff)) -eq "$want" ]; then
    ok
else
    bad "arm64e: _data_const is not a rebase to _hib_data (word ${word:-none}, target offset $want)"
fi
# _signed_function_pointer holds &_target_function, signed: an authenticated
# rebase (auth 1, bind 0, key IA, no address diversity, 32-bit target).
word=$(word_at "$k" "$k.dump" __DATA_CONST __const "$(symbol_address "$k.nm" _signed_function_pointer)")
value=$((16#${word:-0}))
target=$(symbol_address "$k.nm" _target_function)
want=$((16#${target:-0} - LINK_BASE))
if [ -n "$word" ] && [ $(((value >> 63) & 1)) -eq 1 ] && [ $(((value >> 62) & 1)) -eq 0 ] &&
    [ $(((value >> 49) & 3)) -eq 0 ] && [ $(((value >> 48) & 1)) -eq 0 ] &&
    [ $((value & 0xffffffff)) -eq "$want" ]; then
    ok
else
    bad "arm64e: _signed_function_pointer is not an IA-signed rebase to _target_function (word ${word:-none}, target offset $want)"
fi

# strip -x removes the local symbols the export list made, and no global one.
if "$STRIP" -S -x "$k" -o "$k.stripped" 2>"$k.strip.err"; then ok; else bad "cctools strip -S -x failed: $(cat "$k.strip.err")"; fi
llvm-nm "$k.stripped" >"$k.stripped.nm" 2>/dev/null || true
if [ -n "$(symbol_address "$k.nm" _unexported_function)" ] &&
    [ -z "$(symbol_address "$k.stripped.nm" _unexported_function)" ] &&
    [ -n "$(symbol_address "$k.stripped.nm" _alias_function)" ]; then
    ok
else
    bad "arm64e: strip -x did not remove exactly the local symbols"
fi

# ---- -r, the static archive, and a bitcode object ---------------------------

# MakeInc.kernel's pre-LTO step: $(LD) $(ARCH_FLAGS) -r <objects> -o <object>.
if driver arm64e -arch arm64e -r "$work/kernel.arm64.o" "$work/second.arm64.o" \
    -o "$work/joined.arm64.o" >"$work/joined.log" 2>&1; then
    ok
else
    bad "the -r link failed: $(cat "$work/joined.log")"
fi
llvm-objdump --macho --private-headers "$work/joined.arm64.o" >"$work/joined.dump" 2>&1 || true
llvm-nm "$work/joined.arm64.o" >"$work/joined.nm" 2>/dev/null || true
check "-r: the output is not an arm64e MH_OBJECT" \
    grep -qE '^ *MH_MAGIC_64 +ARM64 +E +PAC00 +OBJECT ' "$work/joined.dump"
if [ -n "$(symbol_address "$work/joined.nm" __start)" ] && [ -n "$(symbol_address "$work/joined.nm" _second_function)" ]; then
    ok
else
    bad "-r: the joined object does not define both units' symbols"
fi

# MakeInc.kernel's static-link archive: $(LIBTOOL) -ca -filelist <list> <objects> -o <archive>.
if "$ARCHIVER" -ca -filelist "$work/link.arm64.filelist" "$work/joined.arm64.o" \
    -o "$work/kernel.arm64.a" >"$work/archive.log" 2>&1; then
    ok
else
    bad "the cctools archiver failed: $(cat "$work/archive.log")"
fi
members=$(llvm-ar t "$work/kernel.arm64.a" 2>/dev/null | grep -c '\.o$' || true)
check "the archive holds $members objects, not 3" [ "$members" -eq 3 ]

# The library form of the kernel (BUILD_XNU_LIBRARY): $(LIBTOOL) -static -csD
# -filelist <list> <objects> -o <archive>. -D makes it deterministic, so two
# runs give the same bytes.
for n in 1 2; do
    mkdir -p "$work/library$n"
    if "$ARCHIVER" -static -csD -filelist "$work/link.arm64.filelist" "$work/joined.arm64.o" \
        -o "$work/library$n/libkernel.a" >"$work/library$n.log" 2>&1; then
        ok
    else
        bad "the cctools archiver failed on -static -csD: $(cat "$work/library$n.log")"
    fi
done
check "-static -csD gives the same archive twice" cmp -s "$work/library1/libkernel.a" "$work/library2/libkernel.a"
check "the -D archive has a symbol table llvm-nm reads" [ -n "$(llvm-nm --print-armap "$work/library1/libkernel.a" 2>/dev/null | grep -F ' in ')" ]

# The entry is built without LTO, so ld64 cannot read a bitcode object: it
# names the file in a warning and leaves it out, and the link then fails on
# the symbols the file would have defined. That is why the kernel is built
# with BUILD_LTO=0; this check fails the day the linker takes bitcode.
compile x86_64 "$here/second.c" "$work/second.bc.o" -flto || bad "second.c does not compile to bitcode"
printf 'extern int second_function(void);\nvoid _start(void)\n{\n    for (;;)\n        (void)second_function();\n}\n' >"$work/needs.c"
compile x86_64 "$work/needs.c" "$work/needs.o" || bad "needs.c does not compile"
code=0
driver x86_64 -nostdlib -fapple-kext -Wl,-e,__start -Wl,-kernel -arch x86_64 -mmacosx-version-min=26.0 \
    "$work/needs.o" "$work/second.bc.o" -o "$work/bitcode" >"$work/bitcode.log" 2>&1 || code=$?
if [ "$code" -ne 0 ] && grep -q 'ignoring file .*second.bc.o' "$work/bitcode.log" &&
    grep -q '"_second_function", referenced from' "$work/bitcode.log"; then
    ok
else
    bad "a link that needs a bitcode object did not fail on its symbols (exit $code): $(cat "$work/bitcode.log")"
fi

echo "ld64-kernel-link: $pass checks passed, $fail failed"
[ "$fail" -eq 0 ]
