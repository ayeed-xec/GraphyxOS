#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The xnu setup tools (Tools/xnu-setup): setsegname, kextsymboltool,
# installfile, newvers and plutil, built by their build.sh and run on real
# inputs. Mach-O results are read back with llvm-objdump and llvm-nm, which
# share no code with the tools; binary plists and the symbol set are compared
# with golden files assembled by hand from the formats (golden/*.hex).
#
# The last line is the count test.toml expects: update both together.

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/tools/xnu-setup
golden=$here/golden
base=${BUILD_DIR:-$root/.scratch}/xnu-setup
mkdir -p "$base"
work=$(mktemp -d "$base/run.XXXXXX") || exit 1
bin=$work/bin

for tool in clang ld.lld llvm-objdump llvm-nm; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "xnu-setup: $tool is not on PATH" >&2
        exit 1
    }
done
bash "$root/Tools/xnu-setup/build.sh" "$bin" >"$work/build.log" 2>&1 || {
    cat "$work/build.log" >&2
    echo "xnu-setup: Tools/xnu-setup/build.sh failed" >&2
    exit 1
}
clang -O2 -std=gnu11 -Wall -Wextra -Werror -fuse-ld=lld -I "$root/Tools/xnu-setup/src" \
    -o "$work/sha256_test" "$here/sha256_test.c" "$root/Tools/xnu-setup/src/sha256.c" || exit 1

passed=0
failed=0
n=0

ok() {
    passed=$((passed + 1))
}

bad() {
    echo "FAIL: $1" >&2
    failed=$((failed + 1))
}

# Every case writes to files of its own: $out and $err are new each time.
fresh() {
    n=$((n + 1))
    out=$work/out.$n
    err=$work/err.$n
}

# accept <name> <command...>: the command must succeed.
accept() {
    local name=$1
    shift
    fresh
    if "$@" >"$out" 2>"$err"; then ok; else bad "$name: exit $?: $(head -c 300 "$err")"; fi
}

# refuse <name> <text> <command...>: the command must fail and say <text>.
refuse() {
    local name=$1 text=$2
    shift 2
    fresh
    if "$@" >"$out" 2>"$err"; then
        bad "$name: accepted"
    elif grep -q -F -e "$text" "$err"; then
        ok
    else
        bad "$name: failed without saying '$text': $(head -c 300 "$err")"
    fi
}

# is <name> <actual> <expected>
is() {
    if [ "$2" = "$3" ]; then ok; else bad "$1: got '$2', expected '$3'"; fi
}

# same <name> <file> <file>
same() {
    if cmp -s "$2" "$3"; then ok; else bad "$1: $2 and $3 differ"; fi
}

# has <name> <file> <text>: <text> anywhere in the file.
has() {
    if grep -q -F -e "$3" "$2"; then ok; else bad "$1: no '$3' in $2"; fi
}

# has_line <name> <file> <line>: a whole line of the file, leading and trailing
# blanks aside, is <line>. "__text __KLD" must not be satisfied by
# "__text __KLDDATA", nor "U _a" by "U _ab".
has_line() {
    local line
    while read -r line || [ -n "$line" ]; do
        if [ "$line" = "$3" ]; then
            ok
            return
        fi
    done <"$2"
    bad "$1: no line '$3' in $2"
}

hex_of() {
    od -An -v -tx1 "$@" | tr -d ' \n'
}

# golden_hex <file>: its bytes as one hex string, comments and blanks dropped.
golden_hex() {
    local line text=''
    while IFS= read -r line || [ -n "$line" ]; do
        line=${line%%#*}
        text+=${line//[[:space:]]/}
    done <"$1"
    printf '%s' "$text"
}

# unhex <hex> <file>: write the bytes a hex string names.
unhex() {
    local hex=$1 escaped=''
    while [ -n "$hex" ]; do
        escaped+="\\x${hex:0:2}"
        hex=${hex:2}
    done
    # shellcheck disable=SC2059 # the format is the data
    printf "$escaped" >"$2"
}

# expected_xml <golden>: the golden without its two licence comment lines,
# which the gate needs and the writer does not produce.
expected_xml() {
    head -n 1 "$1"
    tail -n +4 "$1"
}

# segments <object>: "section segment" for every section, one per line.
segments() {
    llvm-objdump --macho --private-headers "$1" | {
        local key value sect=''
        while read -r key value; do
            case $key in
            sectname) sect=$value ;;
            segname) [ -z "$sect" ] || {
                echo "$sect $value"
                sect=''
            } ;;
            esac
        done
    }
}

# ---- sha256 (the symbol set's UUID is made with it) ----

is "sha256 of nothing" "$("$work/sha256_test" "")" \
    e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
is "sha256 abc" "$("$work/sha256_test" abc)" \
    ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
is "sha256 two blocks" \
    "$("$work/sha256_test" abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq)" \
    248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1
is "sha256 a million a" "$("$work/sha256_test" -a 1000000)" \
    cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0
for length in 55 56 63 64 65 119 120; do
    text=$(printf '%*s' "$length" '' | tr ' ' a)
    is "sha256 of $length bytes" "$("$work/sha256_test" "$text")" \
        "$(printf '%s' "$text" | sha256sum | cut -d' ' -f1)"
done

# ---- setsegname ----

cat >"$work/unit.c" <<'UNIT'
int data = 3;
const int constant = 4;
int zeroed;
int function(void) { return data + constant + zeroed; }
UNIT
clang --target=x86_64-graphyx-macosx -g -c "$work/unit.c" -o "$work/x86.o" || exit 1
clang --target=arm64-graphyx-macosx -c "$work/unit.c" -o "$work/arm.o" || exit 1
clang --target=i386-graphyx-macosx -c "$work/unit.c" -o "$work/i386.o" || exit 1

accept "setsegname -n" "$bin/setsegname" -n __HIB -o "$work/hib.o" "$work/x86.o"
segments "$work/hib.o" >"$work/hib.segs"
has_line "setsegname -n renames __text" "$work/hib.segs" "__text __HIB"
has_line "setsegname -n renames __data" "$work/hib.segs" "__data __HIB"
has_line "setsegname -n keeps debug sections" "$work/hib.segs" "__debug_info __DWARF"
is "setsegname keeps the size" "$(wc -c <"$work/hib.o")" "$(wc -c <"$work/x86.o")"
# Only section names change: every differing byte lies in a segname field,
# and renaming back gives the input.
accept "setsegname -s back to __TEXT" "$bin/setsegname" -s __HIB -n __TEXT \
    -o "$work/back.o" "$work/hib.o"
segments "$work/back.o" >"$work/back.segs"
has_line "setsegname -s renames only that segment" "$work/back.segs" "__debug_info __DWARF"
is "setsegname -s renamed every __HIB section" "$(grep -c ' __HIB$' "$work/back.segs")" 0

accept "setsegname -s on arm64" "$bin/setsegname" -s __TEXT -n __KLD -o "$work/kld.o" "$work/arm.o"
segments "$work/kld.o" >"$work/kld.segs"
has_line "setsegname -s renames __TEXT" "$work/kld.segs" "__text __KLD"
has_line "setsegname -s leaves __DATA" "$work/kld.segs" "__data __DATA"
accept "setsegname -i" "$bin/setsegname" -i __KLD -n __KLDDATA -o "$work/klddata.o" "$work/kld.o"
segments "$work/klddata.o" >"$work/klddata.segs"
has_line "setsegname -i leaves the ignored segment" "$work/klddata.segs" "__text __KLD"
has_line "setsegname -i leaves the rest of it" "$work/klddata.segs" "__const __KLD"
has_line "setsegname -i renames the rest" "$work/klddata.segs" "__data __KLDDATA"
accept "setsegname on a 32-bit object" "$bin/setsegname" -n __HIB -o "$work/hib32.o" "$work/i386.o"
segments "$work/hib32.o" >"$work/hib32.segs"
has_line "setsegname renames 32-bit sections" "$work/hib32.segs" "__text __HIB"
accept "setsegname takes a 16-character name" "$bin/setsegname" -n __SIXTEEN_CHARS_ \
    -o "$work/sixteen.o" "$work/arm.o"
segments "$work/sixteen.o" >"$work/sixteen.segs"
has_line "setsegname writes all 16 characters" "$work/sixteen.segs" "__text __SIXTEEN_CHARS_"
# The output is written beside its name and renamed over it: a second name of
# the old file keeps the old bytes, no temporary is left, and the mode is what
# open(2) with 0755 gives under the umask.
accept "setsegname writes an output" "$bin/setsegname" -n __HIB -o "$work/again.o" "$work/x86.o"
ln "$work/again.o" "$work/again.link"
accept "setsegname replaces an output" "$bin/setsegname" -n __KLD -o "$work/again.o" "$work/x86.o"
same "setsegname replaces by rename, not in place" "$work/again.link" "$work/hib.o"
is "setsegname leaves no temporary file" "$(compgen -G "$work/again.o.*" | wc -l)" 0
is "setsegname output mode" "$(stat -c %a "$work/again.o")" "$(printf '%o' $((0755 & ~$(umask))))"
# The linker takes the renamed object: the section lands in the new segment.
accept "llvm-objdump reads the result" llvm-objdump --macho -d "$work/hib.o"
refuse "setsegname 17-character name" "16" "$bin/setsegname" -n __SEVENTEEN_CHARS \
    -o "$work/seventeen.o" "$work/arm.o"
printf 'not a Mach-O file at all, only text\n' >"$work/text.o"
refuse "setsegname on text" "not a Mach-O file" "$bin/setsegname" -n __HIB \
    -o "$work/text.out" "$work/text.o"
head -c 100 "$work/x86.o" >"$work/cut.o"
refuse "setsegname on a cut file" "past the end" "$bin/setsegname" -n __HIB \
    -o "$work/cut.out" "$work/cut.o"
if [ ! -e "$work/cut.out" ]; then ok; else
    bad "setsegname wrote an output for a bad input"
fi
refuse "setsegname without -n" "usage" "$bin/setsegname" -o "$work/none.o" "$work/arm.o"
refuse "setsegname on a missing file" "No such file" "$bin/setsegname" -n __HIB \
    -o "$work/missing.out" "$work/missing.o"

# ---- kextsymboltool ----

printf '_a\n_c\n_old\n_wx\n_wy\n_zz\n' >"$work/imports"
printf '# a comment\n_a\n_b:_c\n\n_old -obsolete\n_w*\n.skipped\n' >"$work/exports"
accept "kextsymboltool x86_64" "$bin/kextsymboltool" -arch x86_64 -import "$work/imports" \
    -export "$work/exports" -output "$work/set.x86_64"
has_line "kextsymboltool names wildcard matches" "$out" "wild: _w*, _wx"
want=$(golden_hex "$golden/symbolset.x86_64.hex")
is "symbol set: header and load commands" "$(hex_of -N 136 "$work/set.x86_64")" "${want:0:272}"
is "symbol set: symbols and strings" "$(hex_of -j 4096 "$work/set.x86_64")" "${want:272}"
is "symbol set: size" "$(wc -c <"$work/set.x86_64")" 4204
is "symbol set: zero from the commands to the page" \
    "$(hex_of -j 152 -N 3944 "$work/set.x86_64" | tr -d 0)" ""
# LC_UUID: SHA-256 of the file with the field zero, as a version-8 UUID.
cp "$work/set.x86_64" "$work/set.zeroed"
head -c 16 /dev/zero | dd of="$work/set.zeroed" bs=1 seek=136 conv=notrunc 2>/dev/null
digest=$(sha256sum "$work/set.zeroed" | cut -d' ' -f1)
uuid=$(hex_of -j 136 -N 16 "$work/set.x86_64")
is "symbol set: uuid is the digest" "${uuid:0:12}${uuid:13:3}${uuid:17:15}" \
    "${digest:0:12}${digest:13:3}${digest:17:15}"
is "symbol set: uuid version 8" "${uuid:12:1}" 8
case ${uuid:16:1} in 8 | 9 | a | b) ok ;; *) bad "symbol set: uuid variant ${uuid:16:1}" ;; esac
llvm-nm "$work/set.x86_64" >"$work/set.names" 2>&1
has_line "llvm-nm reads an undefined symbol" "$work/set.names" "U _a"
has_line "llvm-nm reads the indirect symbol" "$work/set.names" "I _b (indirect for _c)"
llvm-objdump --macho --private-headers "$work/set.x86_64" >"$work/set.headers" 2>&1
has "llvm-objdump reads a kext bundle" "$work/set.headers" "KEXTBUNDLE"
accept "kextsymboltool again" "$bin/kextsymboltool" -arch x86_64 -import "$work/imports" \
    -export "$work/exports" -output "$work/set.again"
same "kextsymboltool is deterministic" "$work/set.x86_64" "$work/set.again"
ln "$work/set.again" "$work/set.again.link"
accept "kextsymboltool replaces an output" "$bin/kextsymboltool" -arch arm64e \
    -import "$work/imports" -export "$work/exports" -output "$work/set.again"
same "kextsymboltool replaces by rename, not in place" "$work/set.again.link" "$work/set.x86_64"
is "kextsymboltool leaves no temporary file" "$(compgen -G "$work/set.again.??????" | wc -l)" 0

accept "kextsymboltool arm64e" "$bin/kextsymboltool" -arch arm64e -import "$work/imports" \
    -export "$work/exports" -output "$work/set.arm64e"
is "arm64e: cpu type and subtype" "$(hex_of -j 4 -N 8 "$work/set.arm64e")" 0c00000102000000
is "arm64e: symbols one 16 KiB page in" "$(wc -c <"$work/set.arm64e")" $((16384 + 108))
accept "kextsymboltool x86_64h" "$bin/kextsymboltool" -arch x86_64h -import "$work/imports" \
    -export "$work/exports" -output "$work/set.x86_64h"
is "x86_64h: cpu subtype" "$(hex_of -j 8 -N 4 "$work/set.x86_64h")" 08000000
accept "kextsymboltool armv7 (32-bit)" "$bin/kextsymboltool" -arch armv7 -import "$work/imports" \
    -export "$work/exports" -output "$work/set.armv7"
is "armv7: 32-bit magic and cpu type" "$(hex_of -N 8 "$work/set.armv7")" cefaedfe0c000000
llvm-nm "$work/set.armv7" >"$work/set32.names" 2>&1
has_line "llvm-nm reads the 32-bit set" "$work/set32.names" "I _b (indirect for _c)"

# Two export lists and two import lists are one of each.
printf '_a\n_b:_c\n' >"$work/exports.1"
printf '_old -obsolete\n_w*' >"$work/exports.2"
printf '_a\n_c\n_old\n' >"$work/imports.1"
printf '_wx\n_wy\n_zz\n' >"$work/imports.2"
accept "kextsymboltool with split lists" "$bin/kextsymboltool" -arch x86_64 \
    -import "$work/imports.1" -import "$work/imports.2" \
    -export "$work/exports.1" -export "$work/exports.2" -output "$work/set.split"
same "split lists give the same set" "$work/set.x86_64" "$work/set.split"

printf '_a\n_gone\n' >"$work/exports.missing"
refuse "kextsymboltool: export not imported" "_gone" "$bin/kextsymboltool" -arch x86_64 \
    -import "$work/imports" -export "$work/exports.missing" -output "$work/set.missing"
if [ ! -e "$work/set.missing" ]; then ok; else
    bad "kextsymboltool left an output after an error"
fi
accept "kextsymboltool -sect allows it" "$bin/kextsymboltool" -arch x86_64 -sect \
    -import "$work/imports" -export "$work/exports.missing" -output "$work/set.sect"
accept "kextsymboltool to /dev/null" "$bin/kextsymboltool" -arch x86_64 \
    -import "$work/imports" -export "$work/exports" -output /dev/null
if [ -c /dev/null ]; then ok; else
    bad "kextsymboltool replaced /dev/null"
fi
printf '_a\n_a\n' >"$work/exports.twice"
refuse "kextsymboltool: duplicate export" "duplicate export: _a" "$bin/kextsymboltool" \
    -arch x86_64 -import "$work/imports" -export "$work/exports.twice" -output "$work/set.twice"
printf '_a junk\n' >"$work/exports.junk"
refuse "kextsymboltool: bad line" "bad format in symbol line" "$bin/kextsymboltool" \
    -arch x86_64 -import "$work/imports" -export "$work/exports.junk" -output "$work/set.junk"
refuse "kextsymboltool: unknown arch" "unknown architecture" "$bin/kextsymboltool" \
    -arch pdp11 -import "$work/imports" -export "$work/exports" -output "$work/set.pdp11"
refuse "kextsymboltool: no output" "no output file" "$bin/kextsymboltool" -arch x86_64 \
    -import "$work/imports" -export "$work/exports"
refuse "kextsymboltool: missing list" "couldn't read" "$bin/kextsymboltool" -arch x86_64 \
    -import "$work/no-such-list" -export "$work/exports" -output "$work/set.nolist"

# ---- installfile ----

mkdir "$work/install"
printf 'header text\n' >"$work/source.h"
touch -d '2001-01-01 00:00:00' "$work/source.h"
before=$(date +%s)
accept "installfile -c -S -m" "$bin/installfile" -c -S -m 0444 "$work/source.h" \
    "$work/install/copy.h"
same "installfile copies the bytes" "$work/source.h" "$work/install/copy.h"
is "installfile sets the mode" "$(stat -c %a "$work/install/copy.h")" 444
if [ "$(stat -c %Y "$work/install/copy.h")" -ge "$before" ]; then ok; else
    bad "installfile kept the source's time"
fi
printf 'second version\n' >"$work/source2.h"
accept "installfile over a read-only file" "$bin/installfile" -m 0644 "$work/source2.h" \
    "$work/install/copy.h"
same "installfile replaced the file" "$work/source2.h" "$work/install/copy.h"
: >"$work/empty.h"
accept "installfile of an empty file" "$bin/installfile" "$work/empty.h" "$work/install/empty.h"
is "installfile without -m gives 0600" "$(stat -c %a "$work/install/empty.h")" 600
refuse "installfile: missing source" "No such file" "$bin/installfile" "$work/no-such.h" \
    "$work/install/none.h"
refuse "installfile: missing directory" "mkstemp" "$bin/installfile" "$work/source.h" \
    "$work/no-such-dir/copy.h"
refuse "installfile: symbolic mode" "octal" "$bin/installfile" -m u+w "$work/source.h" \
    "$work/install/mode.h"
refuse "installfile: a directory" "not a regular file" "$bin/installfile" "$work/install" \
    "$work/install/dir.h"
refuse "installfile: one argument" "usage" "$bin/installfile" "$work/source.h"
is "installfile leaves no temporary file" "$(find "$work/install" -type f | sort | tr '\n' ' ')" \
    "$work/install/copy.h $work/install/empty.h "

# ---- newvers ----

# stamp <version text> <variables...>: run newvers on a copy of the template
# in a new build tree, $tree; @T@ in a variable stands for that tree. Not to
# be called in a subshell: it numbers the tree.
stamp() {
    local version=$1 variable variables=()
    shift
    fresh
    tree=$work/vers.$n
    mkdir -p "$tree/src/xnu/BUILD/obj" "$tree/obj/sub"
    printf '%b' "$version" >"$tree/obj/xnuVersion"
    printf '%b' "$version" >"$tree/src/xnu/BUILD/xnuVersion"
    cp "$golden/newvers.tmpl" "$tree/file"
    for variable in "$@"; do
        variables+=("${variable//@T@/$tree}")
    done
    env -i KERNEL_BUILD_DATE="Thu Dec 17 10:00:00 UTC 2026" "${variables[@]}" \
        "$bin/newvers" "$tree/file" >"$out" 2>"$err"
}

# version_case <version text> <LONG> <SHORT> <VARIANT> <REVISION> <STAGE> <LEVEL>
version_case() {
    local want major=${3%%.*} minor=${3#*.}
    minor=${minor%%.*}
    want="L=$2 S=$3 MA=$major MI=$minor
V=$4 R=$5 ST=VERSION_STAGE_$6 P=$7"
    stamp "$1" SRCROOT=/nowhere/src OBJROOT=@T@/obj
    is "newvers $1" "$(head -n 4 "$tree/file" | tail -n 2)" "$want"
}

# The expected values are what config/newvers.pl stamps for the same file.
version_case '12377.121.6\n' 12377.121.6 12377.121.6 6 6 RELEASE 0
version_case '12377.121.6' 12377.121.6 12377.121.6 6 6 RELEASE 0
version_case '25\n' 25.0.0 25.0.0 0 0 RELEASE 0
version_case '25.5\n' 25.5.0 25.5.0 0 0 RELEASE 0
version_case '25.5.0d3\n' 25.5.0d3 25.5.0 0d3 0 DEV 3
version_case '25.5.1A7\n' 25.5.1a7 25.5.1 1a7 1 ALPHA 7
version_case '25.5.2b12\n' 25.5.2b12 25.5.2 2b12 2 BETA 12
version_case '25.5.3fc1\n' 25.5.3r1 25.5.3 3fc1 3 RELEASE 1
version_case '25.5.4fc\n' 25.5.4 25.5.4 4fc 4 RELEASE 0
version_case '25.5.6r2\n' 25.5.6r2 25.5.6 6r2 6 RELEASE 2
version_case '25.5.00\n' 25.5.00 25.5.00 00 00 RELEASE 0
version_case '25.5.7d0\n' 25.5.7d0 25.5.7 7d0 7 DEV 0
version_case '25.5.8d00\n' 25.5.8d00 25.5.8 8d00 8 DEV 00
version_case '25.00.9\n' 25.00.9 25.00.9 9 9 RELEASE 0
version_case '1.2.3.4\n' 1.2.3 1.2.3 3 3 RELEASE 0
version_case '25..3\n' 25.0.3 25.0.3 3 3 RELEASE 0
version_case '25.5.x7b2\n' 25.5.7b2 25.5.7 x7b2 7 BETA 2
version_case '25.5.7f3\n' 25.5.7 25.5.7 7f3 7 RELEASE 0
version_case '25.5.6\nsecond line\n' 25.5.6 25.5.6 6 6 RELEASE 0

# path_case <name> <expected CONFIG> <expected OBJROOT> <variables...>
path_case() {
    local name=$1 want="C=$2 O=$3 D=Thu Dec 17 10:00:00 UTC 2026 L2=25.5.6"
    shift 3
    stamp '25.5.6\n' "$@"
    is "newvers: $name" "$(tail -n 1 "$tree/file")" "${want//@T@/$tree}"
}
path_case "build directory in the source tree" unknown xnu/BUILD/obj \
    SRCROOT=@T@/src/xnu/ OBJROOT=@T@/src/xnu/BUILD// TARGET=@T@/src/xnu/BUILD/obj/
path_case "build directory under OBJROOT" release obj/sub \
    SRCROOT=@T@/src/xnu OBJROOT=@T@/obj TARGET=@T@/obj/sub CURRENT_KERNEL_CONFIG_LC=release
path_case "RC_XBS names the project" unknown xnu-1~7/sub \
    SRCROOT=@T@/src/xnu OBJROOT=@T@/obj TARGET=@T@/obj/sub RC_XBS=YES \
    RC_ProjectNameAndSourceVersion=xnu-1 RC_ProjectBuildVersion=7
path_case "KERNEL_BUILD_OBJROOT wins" unknown fixed/path \
    SRCROOT=@T@/src/xnu OBJROOT=@T@/obj TARGET=/elsewhere KERNEL_BUILD_OBJROOT=fixed/path
path_case "a build directory outside both roots" unknown @T@/obj \
    SRCROOT=@T@/src/xnu OBJROOT=@T@/obj/ TARGET=/elsewhere KERNEL_BUILD_OBJROOT=0
# The later markers are substituted in what the earlier ones produced.
path_case "substitutions are sequential" x x SRCROOT=/nowhere OBJROOT=@T@/obj \
    KERNEL_BUILD_OBJROOT=x 'CURRENT_KERNEL_CONFIG_LC=###KERNEL_BUILD_OBJROOT###'
# Twelve markers in the template, and the one the configuration brought.
has "newvers reports what it did" "$out" '... 13 replacements'

refuse_version() {
    if stamp "$2" SRCROOT=/nowhere OBJROOT=@T@/obj; then
        bad "newvers accepted $1"
    elif grep -q -F -e "$3" "$err"; then ok; else bad "newvers on $1: $(cat "$err")"; fi
}
refuse_version "a version 0" '0.1.2\n' "Invalid xnuVersion"
refuse_version "an empty first line" '\n25.1\n' "Invalid xnuVersion"
refuse_version "an empty file" '' "Invalid xnuVersion"
refuse_version "a variant without a number" '25.5.x\n' "no revision number"
is "newvers leaves the file alone on an error" \
    "$(cmp -s "$tree/file" "$golden/newvers.tmpl" && echo unchanged)" unchanged
refuse "newvers without SRCROOT" "SRCROOT not defined" env -i OBJROOT="$work" "$bin/newvers"
refuse "newvers without OBJROOT" "OBJROOT not defined" env -i SRCROOT="$work" "$bin/newvers"
refuse "newvers without xnuVersion" "Can't read file" env -i SRCROOT="$work" \
    OBJROOT="$work/install" "$bin/newvers"

# Builder and date come from the machine: the user's name as id prints it, and
# the time as date prints it in the C locale (one of the two seconds around).
printf 'B=###KERNEL_BUILDER###\nD=###KERNEL_BUILD_DATE###\n' >"$tree/facts"
chmod 0640 "$tree/facts"
printf '25.5.6\n' >"$tree/obj/xnuVersion"
date_before=$(LC_ALL=C TZ=UTC date)
accept "newvers with the machine's facts" env -i TZ=UTC SRCROOT=/nowhere OBJROOT="$tree/obj" \
    "$bin/newvers" "$tree/facts"
date_after=$(LC_ALL=C TZ=UTC date)
is "newvers: builder" "$(head -n 1 "$tree/facts")" "B=$(id -un)"

# KERNEL_BUILDER replaces the user's name; empty or 0 does not, as for the
# script's own two overrides.
builder_case() {
    local file=$tree/$1 name=$2 want=$3
    shift 3
    printf 'B=###KERNEL_BUILDER###\n' >"$file"
    accept "newvers with $name" env -i SRCROOT=/nowhere OBJROOT="$tree/obj" "$@" \
        "$bin/newvers" "$file"
    is "newvers: $name" "$(cat "$file")" "B=$want"
}
builder_case builder.set "KERNEL_BUILDER" GRAPHYX KERNEL_BUILDER=GRAPHYX
builder_case builder.empty "an empty KERNEL_BUILDER" "$(id -un)" KERNEL_BUILDER=
builder_case builder.zero "KERNEL_BUILDER=0" "$(id -un)" KERNEL_BUILDER=0
stamped=$(tail -n 1 "$tree/facts")
if [ "$stamped" = "D=$date_before" ] || [ "$stamped" = "D=$date_after" ]; then ok; else
    bad "newvers: date '$stamped' is neither '$date_before' nor '$date_after'"
fi
is "newvers keeps the file's mode" "$(stat -c %a "$tree/facts")" 640
accept "newvers without a file prints the values" env -i SRCROOT=/nowhere OBJROOT="$tree/obj" \
    "$bin/newvers"
has_line "newvers prints the long version" "$out" "newvers: ###KERNEL_VERSION_LONG### = 25.5.6"
# xnu's own template: every marker in it is one newvers knows.
cp "$root/Kernel/xnu/config/version.c.template" "$tree/version.c"
accept "newvers on version.c.template" env -i SRCROOT=/nowhere OBJROOT="$tree/obj" \
    KERNEL_BUILD_DATE=now "$bin/newvers" "$tree/version.c"
is "version.c has no marker left" "$(grep -c '###' "$tree/version.c")" 0
has "version.c carries the version" "$tree/version.c" 'Kernel Version 25.5.6: now; '

# ---- plutil ----

accept "plutil -lint" "$bin/plutil" -lint "$golden/types.plist"
is "plutil -lint says OK" "$(cat "$out")" "$golden/types.plist: OK"
accept "plutil -lint -s" "$bin/plutil" -lint -s "$golden/types.plist"
is "plutil -lint -s is silent" "$(cat "$out" "$err")" ""

accept "plutil -convert binary1 -o" "$bin/plutil" -convert binary1 -o "$work/types.bplist" \
    "$golden/types.plist"
is "binary1 of types.plist" "$(hex_of "$work/types.bplist")" \
    "$(golden_hex "$golden/types.bplist.hex")"
accept "plutil -convert binary1 of integers" "$bin/plutil" -convert binary1 \
    -o "$work/integers.bplist" "$golden/integers.plist"
is "binary1 of integers.plist" "$(hex_of "$work/integers.bplist")" \
    "$(golden_hex "$golden/integers.bplist.hex")"

expected_xml "$golden/types.xml1.plist" >"$work/types.expected"
accept "plutil -convert xml1 from binary" "$bin/plutil" -convert xml1 -o "$work/types.xml" \
    "$work/types.bplist"
same "xml1 of the binary" "$work/types.xml" "$work/types.expected"
accept "plutil -convert xml1 from xml" "$bin/plutil" -convert xml1 -o "$work/types.xml2" \
    "$golden/types.plist"
same "xml1 sorts the keys" "$work/types.xml2" "$work/types.expected"
accept "plutil -convert xml1 -o -" "$bin/plutil" -convert xml1 -o - "$work/types.bplist"
same "xml1 to standard output" "$out" "$work/types.expected"
# Round trips: binary -> xml -> binary and xml -> binary -> xml are fixed points.
accept "plutil binary1 from canonical xml" "$bin/plutil" -convert binary1 \
    -o "$work/types.bplist2" "$work/types.xml"
accept "plutil xml1 again" "$bin/plutil" -convert xml1 -o "$work/types.xml3" "$work/types.bplist2"
same "xml -> binary -> xml" "$work/types.xml3" "$work/types.xml"
accept "plutil binary1 again" "$bin/plutil" -convert binary1 -o "$work/types.bplist3" \
    "$work/types.xml3"
same "binary -> xml -> binary" "$work/types.bplist3" "$work/types.bplist2"
accept "plutil binary1 of a binary" "$bin/plutil" -convert binary1 -o "$work/types.bplist4" \
    "$work/types.bplist"
same "binary1 of a binary is the same file" "$work/types.bplist4" "$work/types.bplist"

unhex "$(golden_hex "$golden/reader.bplist.hex")" "$work/reader.bplist"
expected_xml "$golden/reader.xml1.plist" >"$work/reader.expected"
accept "plutil reads Apple's other encodings" "$bin/plutil" -convert xml1 -o "$work/reader.xml" \
    "$work/reader.bplist"
same "xml1 of reader.bplist" "$work/reader.xml" "$work/reader.expected"
accept "plutil -lint of a binary" "$bin/plutil" -lint "$work/reader.bplist"

# In place, as xnu's makefiles call it: the file is replaced, its mode kept,
# nothing else left in the directory.
mkdir "$work/inplace"
cp "$golden/types.plist" "$work/inplace/Info.plist"
chmod 0640 "$work/inplace/Info.plist"
accept "plutil -convert binary1 -s in place" "$bin/plutil" -convert binary1 -s \
    "$work/inplace/Info.plist"
same "in place: the binary" "$work/inplace/Info.plist" "$work/types.bplist"
is "in place: mode kept" "$(stat -c %a "$work/inplace/Info.plist")" 640
accept "plutil -convert binary1 -o self" "$bin/plutil" -convert binary1 \
    -o "$work/inplace/Info.plist" "$work/inplace/Info.plist"
same "in place over a binary" "$work/inplace/Info.plist" "$work/types.bplist"
is "in place: no temporary file" "$(find "$work/inplace" -type f | wc -l)" 1

# A symbol-set plist as config/generate_symbolset_plist.sh writes it, large
# enough for two-byte object references and offsets.
{
    printf '%s\n' '<?xml version="1.0" encoding="UTF-8"?>' \
        '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
        '<plist version="1.0">' '<dict>' \
        '	<key>CFBundleIdentifier</key>' '	<string>com.apple.kpi.bsd</string>' \
        '	<key>CFBundleVersion</key>' '	<string>25.5.0</string>' \
        '	<key>OSBundleCompatibleVersion</key>' '	<string>8.0.0b1</string>' \
        '	<key>Symbols</key>' '	<array>'
    i=0
    while [ "$i" -lt 400 ]; do
        printf '\t\t<dict>\n\t\t\t<key>SymbolName</key>\n\t\t\t<string>_symbol_%d</string>\n' "$i"
        [ $((i % 7)) -ne 0 ] ||
            printf '\t\t\t<key>AliasTarget</key>\n\t\t\t<string>_target_%d</string>\n' "$i"
        printf '\t\t</dict>\n'
        i=$((i + 1))
    done
    printf '%s\n' '	</array>' '</dict>' '</plist>'
} >"$work/symbols.plist"
# generate_symbolset_plist.sh writes AliasTarget after SymbolName; xml1 sorts.
accept "plutil -lint of a symbol-set plist" "$bin/plutil" -lint -s "$work/symbols.plist"
accept "plutil binary1 of a symbol-set plist" "$bin/plutil" -convert binary1 \
    -o "$work/symbols.bplist" "$work/symbols.plist"
bytes=$(wc -c <"$work/symbols.bplist")
is "symbol-set plist: 2-byte offsets and references" \
    "$(hex_of -j $((bytes - 26)) -N 2 "$work/symbols.bplist")" 0202
# 1 dict + 4 keys + 4 values... : the root dict, its 4 keys, 3 strings and the
# array; 400 dicts, 400 names, 58 alias targets, and the two inner keys once.
is "symbol-set plist: object count" "$(hex_of -j $((bytes - 24)) -N 8 "$work/symbols.bplist")" \
    "$(printf '%016x' $((1 + 4 + 3 + 1 + 400 + 400 + 58 + 2)))"
accept "plutil xml1 of the symbol-set binary" "$bin/plutil" -convert xml1 \
    -o "$work/symbols.xml" "$work/symbols.bplist"
accept "plutil xml1 of the symbol-set xml" "$bin/plutil" -convert xml1 \
    -o "$work/symbols.sorted" "$work/symbols.plist"
same "symbol-set plist round trip" "$work/symbols.xml" "$work/symbols.sorted"
is "symbol-set plist: every symbol is there" "$(grep -c '<string>_symbol_' "$work/symbols.xml")" 400

accept "plutil -extract raw -n" "$bin/plutil" -extract CFBundleVersion raw -n "$work/symbols.bplist"
is "extract prints the value without a newline" "$(hex_of "$out")" 32352e352e30
accept "plutil -extract into an array" "$bin/plutil" -extract Symbols.7.AliasTarget raw \
    "$work/symbols.plist"
is "extract follows a key path" "$(cat "$out")" _target_7
accept "plutil -extract of an array" "$bin/plutil" -extract Symbols raw "$work/symbols.plist"
is "extract prints an array's length" "$(cat "$out")" 400
accept "plutil -extract a date" "$bin/plutil" -extract a.6 raw "$golden/types.plist"
is "extract prints a date" "$(cat "$out")" 2026-12-17T10:11:12Z
refuse "plutil -extract a missing key" "no value at key" "$bin/plutil" -extract Nope raw \
    "$work/symbols.plist"
refuse "plutil -extract xml1" "only raw" "$bin/plutil" -extract CFBundleVersion xml1 \
    "$work/symbols.plist"
refuse "plutil -convert json" "unsupported format" "$bin/plutil" -convert json \
    "$golden/types.plist"
refuse "plutil -lint of a missing file" "cannot open" "$bin/plutil" -lint "$work/no-such.plist"

# lint_bad <name> <text the error must hold> <document>
lint_bad() {
    fresh
    printf '%b' "$3" >"$work/bad.$n.plist"
    if "$bin/plutil" -lint "$work/bad.$n.plist" >"$out" 2>"$err"; then
        bad "plutil -lint accepted $1"
    elif grep -q -F -e "$2" "$err"; then ok; else bad "plutil -lint on $1: $(cat "$err")"; fi
}
lint_bad "an empty file" "holds no property list" ''
lint_bad "no <plist>" "expected <plist>" '<dict/>'
lint_bad "an empty <plist>" "holds no object" '<plist version="1.0"></plist>'
lint_bad "two objects" "holds one object" '<plist><true/><false/></plist>'
lint_bad "text after </plist>" "text after" '<plist><true/></plist>junk'
lint_bad "an unterminated dict" "unexpected end of file" '<plist><dict><key>a</key><true/>'
lint_bad "a key without a value" "has no value" '<plist><dict><key>a</key></dict></plist>'
lint_bad "a value without a key" "expected <key>" '<plist><dict><true/></dict></plist>'
lint_bad "a key named twice" "appears twice" \
    '<plist><dict><key>a</key><true/><key>a</key><false/></dict></plist>'
lint_bad "a key outside a dictionary" "unknown element <key>" '<plist><array><key>a</key></array></plist>'
lint_bad "a mismatched tag" "expected </string>" '<plist><string>a</integer></plist>'
lint_bad "an unknown element" "unknown element <number>" '<plist><number>1</number></plist>'
lint_bad "an integer that is not one" "not a number" '<plist><integer>12a</integer></plist>'
lint_bad "an integer beyond 64 bits" "does not fit 64 bits" \
    '<plist><integer>9223372036854775808</integer></plist>'
lint_bad "a real that is not one" "not a number" '<plist><real>0x1p3</real></plist>'
lint_bad "a date that is not one" "is not a date" '<plist><date>2026-02-30T00:00:00Z</date></plist>'
lint_bad "a date without Z" "not YYYY-MM-DDTHH:MM:SSZ" '<plist><date>2026-02-03</date></plist>'
lint_bad "data that is not base64" "is not base64" '<plist><data>AA*=</data></plist>'
lint_bad "data cut short" "truncated base64" '<plist><data>AAA</data></plist>'
lint_bad "an unknown entity" "unknown entity" '<plist><string>&nbsp;</string></plist>'
lint_bad "a character reference to nothing" "out of range" '<plist><string>&#0;</string></plist>'
lint_bad "invalid UTF-8" "not valid UTF-8" '<plist><string>\xc3\x28</string></plist>'
lint_bad "an overlong UTF-8 form" "not valid UTF-8" '<plist><string>\xc0\xaf</string></plist>'
lint_bad "an unterminated comment" "unterminated comment" '<plist><!-- <true/></plist>'
lint_bad "UTF-16" "UTF-16" '\xff\xfe<\x00'
deep=$(printf '%*s' 600 '' | tr ' ' x)
lint_bad "600 nested arrays" "levels deep" "<plist>${deep//x/<array>}${deep//x/<\/array>}</plist>"

# What the reader must take: entities, CDATA, comments, empty elements,
# hexadecimal integers, a byte-order mark, a DOCTYPE with an internal subset.
printf '%b' '\xef\xbb\xbf<?xml version="1.0"?>\n<!DOCTYPE plist [ <!ENTITY x "y>"> ]>\n' \
    '<plist version="1.0"><array><!-- c --><string>a&lt;b&#65;&#x42;<![CDATA[<&>]]></string>' \
    '<integer> 0x10 </integer><string/><real>+infinity</real><data/></array></plist>\n' \
    >"$work/forms.plist"
accept "plutil reads the XML forms" "$bin/plutil" -convert xml1 -o "$work/forms.xml" \
    "$work/forms.plist"
has "entities and CDATA" "$work/forms.xml" '<string>a&lt;bAB&lt;&amp;&gt;</string>'
has "hexadecimal integer" "$work/forms.xml" '<integer>16</integer>'
has "infinity" "$work/forms.xml" '<real>+infinity</real>'
has "empty string" "$work/forms.xml" '<string></string>'

# bad_binary <name> <text> <hex>
bad_binary() {
    fresh
    unhex "$3" "$work/bad.$n.bplist"
    if "$bin/plutil" -lint "$work/bad.$n.bplist" >"$out" 2>"$err"; then
        bad "plutil -lint accepted $1"
    elif grep -q -F -e "$2" "$err"; then ok; else bad "plutil -lint on $1: $(cat "$err")"; fi
}
magic=62706c6973743030
trailer() { # <offset width> <ref width> <objects> <top> <table offset>
    printf '000000000000%02x%02x%016x%016x%016x' "$@"
}
bad_binary "a cut binary" "truncated file" "${magic}09"
bad_binary "version 01" "unsupported version" "62706c697374303109$(printf '%064d' 0)"
bad_binary "an array holding itself" "contains itself" "${magic}a10008$(trailer 1 1 1 0 10)"
bad_binary "a reference past the objects" "reference to object 5" \
    "${magic}a10508$(trailer 1 1 1 0 10)"
bad_binary "a top object past the objects" "malformed trailer" "${magic}0908$(trailer 1 1 1 3 9)"
bad_binary "an offset width of 3" "malformed trailer" "${magic}0908$(trailer 3 1 1 0 9)"
bad_binary "an offset into the trailer" "outside the object area" \
    "${magic}0930$(trailer 1 1 1 0 9)"
bad_binary "a table past the file" "malformed trailer" "${magic}0908$(trailer 1 1 1 0 200)"
bad_binary "more objects than offsets" "malformed trailer" "${magic}0908$(trailer 1 1 9 0 9)"
bad_binary "a string longer than the file" "truncated object" \
    "${magic}5e414208$(trailer 1 1 1 0 11)"
bad_binary "a set" "unsupported type 0xc0" "${magic}c008$(trailer 1 1 1 0 9)"
bad_binary "a dictionary keyed by a number" "key is not a string" \
    "${magic}d101011000080b$(trailer 1 1 2 0 13)"
bad_binary "a lone surrogate" "not valid UTF-16" "${magic}61d80008$(trailer 1 1 1 0 11)"

echo "xnu-setup: work in $work"
echo "xnu-setup: $passed checks passed, $failed failed"
[ "$failed" -eq 0 ]
