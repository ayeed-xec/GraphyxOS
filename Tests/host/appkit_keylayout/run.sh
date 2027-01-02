#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Builds AppKit's key layout generator with sanitizers, checks that it refuses what it does
# not understand, makes a table from the fixture and checks the key layout core on it
# against the rules of keylayout.h. Works in a new folder under BUILD_DIR, or under a new
# temporary one, deletes nothing and overwrites nothing.
set -euo pipefail
set -o noclobber

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
src="$root/Frameworks/AppKit/src/core"
tools="$root/Frameworks/AppKit/tools"
base="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$base"
# The generator refuses to write over a file, so every run has a folder of its own.
out="$(mktemp -d "$base/run.XXXXXX")"

warn=(-std=c11 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wpointer-arith
    -Wstrict-prototypes -Wmissing-prototypes)
san=(-O1 "-fsanitize=address,undefined" -fno-sanitize-recover=all)

clang "${warn[@]}" "${san[@]}" -I "$src" "$tools/keylayout_gen.c" -o "$out/keylayout_gen"

platform="$here/fixture/platform.xml"
refused=0

# refuse <name> <platform> <layout>: the generator must exit 1, say why, and write no file.
# A crash or a sanitizer report has another status and fails here.
refuse() {
    local name=$1 status=0
    "$out/keylayout_gen" "$2" "$3" bad_layout "$out/$name.c" 2>"$out/$name.err" || status=$?
    if [ "$status" -ne 1 ] || [ -e "$out/$name.c" ] || [ ! -s "$out/$name.err" ]; then
        echo "appkit_keylayout: FAIL: $name: exit status $status, or an output file, or no message"
        exit 1
    fi
    refused=$((refused + 1))
}

# refuse_layout <name> <what is inside <keyboard>>
refuse_layout() {
    printf '<?xml version="1.0" encoding="UTF-8" ?>\n<keyboard locale="und-t-k0-bad">\n%s\n</keyboard>\n' \
        "$2" >"$out/$1.xml"
    refuse "$1" "$platform" "$out/$1.xml"
}

good='<keyMap><map iso="C01" to="a"/></keyMap>'

refuse_layout unknown-in-keymap '<keyMap><map iso="C01" to="a"/><flicks iso="C01"/></keyMap>'
refuse_layout unknown-in-transforms \
    "$good"'<transforms type="simple"><reorder from="ab" to="c"/></transforms>'
refuse_layout unknown-in-keyboard "$good"'<settings fallback="omit"/>'
refuse_layout unknown-attribute '<keyMap><map iso="C01" to="a" longPress="b c"/></keyMap>'
refuse_layout unknown-modifier "$good"'<keyMap modifiers="shift+hyper?"><map iso="C01" to="A"/></keyMap>'
refuse_layout empty-modifier "$good"'<keyMap modifiers="shift+"><map iso="C01" to="A"/></keyMap>'
refuse_layout first-not-base '<keyMap modifiers="shift"><map iso="C01" to="A"/></keyMap>'
refuse_layout output-too-long '<keyMap><map iso="C01" to="123456789"/></keyMap>'
refuse_layout output-too-long-astral '<keyMap><map iso="C01" to="\u{1F600 1F600 1F600 1F600 41}"/></keyMap>'
refuse_layout transform-too-long \
    "$good"'<transforms type="simple"><transform from="^a" to="123456789"/></transforms>'
refuse_layout transform-from-short \
    "$good"'<transforms type="simple"><transform from="a" to="b"/></transforms>'
refuse_layout transforms-disagree \
    "$good"'<transforms type="simple"><transform from="^a" to="b"/><transform from="^a" to="c"/></transforms>'
refuse_layout transforms-type "$good"'<transforms type="final"><transform from="^a" to="b"/></transforms>'
refuse_layout dead-too-long \
    '<keyMap><map iso="C01" to="12345"/></keyMap><transforms type="simple"><transform from="12345a" to="b"/></transforms>'
refuse_layout unclosed-tag '<keyMap><map iso="C01" to="a"></keyMap>'
refuse_layout unclosed-value '<keyMap><map iso="C01" to="a/></keyMap>'
refuse_layout unknown-entity '<keyMap><map iso="C01" to="&nbsp;"/></keyMap>'
refuse_layout bad-reference '<keyMap><map iso="C01" to="&#xD800;"/></keyMap>'
refuse_layout bad-escape '<keyMap><map iso="C01" to="\u{110000}"/></keyMap>'
refuse_layout escape-not-hex '<keyMap><map iso="C01" to="\u{4G}"/></keyMap>'
refuse_layout escape-unclosed '<keyMap><map iso="C01" to="\u{41"/></keyMap>'
refuse_layout escape-unknown '<keyMap><map iso="C01" to="\n"/></keyMap>'
refuse_layout escape-surrogate '<keyMap><map iso="C01" to="\u{DC00}"/></keyMap>'
refuse_layout iso-unknown '<keyMap><map iso="Z99" to="a"/></keyMap>'
refuse_layout iso-twice '<keyMap><map iso="C01" to="a"/><map iso="C01" to="b"/></keyMap>'
refuse_layout attribute-twice '<keyMap><map iso="C01" to="a" to="b"/></keyMap>'
refuse_layout transform-maybe '<keyMap><map iso="C01" to="a" transform="maybe"/></keyMap>'
refuse_layout no-keymap '<names><name value="none"/></names>'
refuse_layout text-content '<keyMap>a<map iso="C01" to="a"/></keyMap>'
refuse_layout not-utf8 "$(printf '<keyMap><map iso="C01" to="\377"/></keyMap>')"
refuse_layout overlong-utf8 "$(printf '<keyMap><map iso="C01" to="\300\257"/></keyMap>')"

printf '<keyboard locale="und-t-k0-bad">%s</keyboard><keyboard/>\n' "$good" >"$out/two-roots.xml"
refuse two-roots "$platform" "$out/two-roots.xml"
printf '<keyboard locale="und-t-k0-bad">%s\n' "$good" >"$out/no-end.xml"
refuse no-end "$platform" "$out/no-end.xml"
printf '<keyboard locale="und */ bad">%s</keyboard>\n' "$good" >"$out/bad-locale.xml"
refuse bad-locale "$platform" "$out/bad-locale.xml"
printf '<!DOCTYPE keyboard [<!ENTITY a "b">]>\n<keyboard locale="und-t-k0-bad">%s</keyboard>\n' \
    "$good" >"$out/internal-subset.xml"
refuse internal-subset "$platform" "$out/internal-subset.xml"
refuse missing-layout "$platform" "$out/there-is-no-such-file.xml"

printf '<platform id="bad"><hardwareMap><map keycode="128" iso="C01"/></hardwareMap></platform>\n' \
    >"$out/platform-keycode.xml"
refuse platform-keycode "$out/platform-keycode.xml" "$here/fixture/layout.xml"
printf '<platform id="bad"><hardwareMap><map keycode="1" iso="C01"/><map keycode="1" iso="C02"/></hardwareMap></platform>\n' \
    >"$out/platform-twice.xml"
refuse platform-twice "$out/platform-twice.xml" "$here/fixture/layout.xml"
printf '<platform id="bad"><hardwareMap><map keycode="0x1" iso="C01"/></hardwareMap></platform>\n' \
    >"$out/platform-hex.xml"
refuse platform-hex "$out/platform-hex.xml" "$here/fixture/layout.xml"

# The fixture, and then once more onto the file that now exists: refused, and the file kept.
"$out/keylayout_gen" "$platform" "$here/fixture/layout.xml" fixture_layout "$out/fixture_layout.c"
status=0
"$out/keylayout_gen" "$platform" "$out/no-keymap.xml" fixture_layout "$out/fixture_layout.c" \
    2>"$out/overwrite.err" || status=$?
status_again=0
"$out/keylayout_gen" "$platform" "$here/fixture/layout.xml" fixture_layout "$out/fixture_layout.c" \
    2>"$out/overwrite-again.err" || status_again=$?
"$out/keylayout_gen" "$platform" "$here/fixture/layout.xml" fixture_layout "$out/fixture_layout_2.c"
if [ "$status" -ne 1 ] || [ "$status_again" -ne 1 ] ||
    ! cmp -s "$out/fixture_layout.c" "$out/fixture_layout_2.c"; then
    echo "appkit_keylayout: FAIL: an existing output file was not refused, or was changed"
    exit 1
fi
echo "appkit_keylayout: $refused malformed inputs refused"

clang "${warn[@]}" "${san[@]}" -I "$src" "$here/check.c" "$out/fixture_layout.c" \
    "$src/keylayout.c" -o "$out/check"
"$out/check"
