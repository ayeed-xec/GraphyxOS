#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# ADR-1090: forge census says what a Mach-O program needs and what a built root
# lacks of it. The fixtures are linked here, by clang and ld64.lld, from the C
# files beside this script: a program, the libraries it is linked against
# (full/) and the smaller root it is compared with (root/). forge test sets
# FORGE to the forge that runs this script.
#
# Every run works in a new directory under forge-tests/ in BUILD_DIR (default:
# the generated build/) and deletes nothing (AGENTS.md), so runs accumulate.

set -uo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
here=$root/Tests/forge/census
work=${BUILD_DIR:-$root/build}/forge-tests
mkdir -p "$work"
dir=$(mktemp -d "$work/census.XXXXXX")

passed=0
failed=0

ok() {
	passed=$((passed + 1))
}

bad() {
	echo "FAIL: $1" >&2
	failed=$((failed + 1))
}

out=''
expect_ok() {
	local name=$1
	shift
	if out=$("$@" 2>&1); then ok; else bad "$name: exited non-zero: $out"; fi
}

expect_fail() {
	local name=$1
	shift
	if out=$("$@" 2>&1); then bad "$name: accepted the input"; else ok; fi
}

expect_contains() {
	local name=$1
	local needle=$2
	case $out in
	*"$needle"*) ok ;;
	*) bad "$name: expected \"$needle\" in: $out" ;;
	esac
}

expect_lacks() {
	local name=$1
	local needle=$2
	case $out in
	*"$needle"*) bad "$name: did not expect \"$needle\" in: $out" ;;
	*) ok ;;
	esac
}

# build ARCH FIXUPS: the libraries and the program for one architecture, under
# $dir/ARCH. FIXUPS is the linker's switch for the program's fixup format.
build() {
	local arch=$1 fixups=$2 to=$dir/$1 flags
	flags=(--target="$arch-graphyx-macosx13.0" -O1 -Wall -Wextra -Werror -c)
	local link=(ld64.lld -arch "$arch" -platform_version macos 13.0 14.0)
	mkdir -p "$to/full/usr/lib/system" "$to/root/usr/lib/system" "$to/app/bin" "$to/app/lib" "$to/obj" || return 1
	clang "${flags[@]}" -DFULL "$here/system.c" -o "$to/obj/system-full.o" &&
		clang "${flags[@]}" "$here/system.c" -o "$to/obj/system.o" &&
		clang "${flags[@]}" "$here/umbrella.c" -o "$to/obj/umbrella.o" &&
		clang "${flags[@]}" -DLIBZ "$here/other.c" -o "$to/obj/z.o" &&
		clang "${flags[@]}" -DLIBWEAK "$here/other.c" -o "$to/obj/weak.o" &&
		clang "${flags[@]}" -DLIBPEER "$here/other.c" -o "$to/obj/peer.o" &&
		clang "${flags[@]}" "$here/program.c" -o "$to/obj/program.o" || return 1
	local tree
	for tree in full root; do
		local object=$to/obj/system.o
		[ "$tree" = full ] && object=$to/obj/system-full.o
		"${link[@]}" -dylib -install_name /usr/lib/system/libsystem_c.dylib \
			-current_version 1583.0.0 -compatibility_version 1.0.0 \
			-o "$to/$tree/usr/lib/system/libsystem_c.dylib" "$object" &&
			"${link[@]}" -dylib -install_name /usr/lib/libSystem.B.dylib \
				-current_version 1356.0.0 -compatibility_version 1.0.0 \
				-reexport_library "$to/$tree/usr/lib/system/libsystem_c.dylib" \
				-o "$to/$tree/usr/lib/libSystem.B.dylib" "$to/obj/umbrella.o" || return 1
	done
	"${link[@]}" -dylib -install_name /usr/lib/libz.1.dylib -current_version 1.2.12 \
		-compatibility_version 1.0.0 -o "$to/full/usr/lib/libz.1.dylib" "$to/obj/z.o" &&
		"${link[@]}" -dylib -install_name /usr/lib/libweak.dylib \
			-o "$to/full/usr/lib/libweak.dylib" "$to/obj/weak.o" &&
		"${link[@]}" -dylib -install_name @rpath/libpeer.dylib -current_version 2.5.0 \
			-compatibility_version 2.0.0 -o "$to/app/lib/libpeer.dylib" "$to/obj/peer.o" &&
		"${link[@]}" "$fixups" -syslibroot "$to/full" -rpath @loader_path/../lib -o "$to/app/bin/program" "$to/obj/program.o" \
			"$to/full/usr/lib/libSystem.B.dylib" "$to/full/usr/lib/libz.1.dylib" \
			-weak_library "$to/full/usr/lib/libweak.dylib" "$to/app/lib/libpeer.dylib"
}

if ! build x86_64 -no_fixup_chains >"$dir/build-x86_64.log" 2>&1 ||
	! build arm64 -fixup_chains >"$dir/build-arm64.log" 2>&1; then
	echo "FAIL: the fixtures did not build: $(cat "$dir"/build-*.log)" >&2
	echo "census: 0 passed, 1 failed"
	exit 1
fi

x86=$dir/x86_64
arm=$dir/arm64

# x86_64: bind opcodes, no signature, compared with the smaller root.
expect_ok "census x86_64" "$FORGE" census --sysroot "$x86/root" "$x86/app/bin/program"
expect_contains "the architecture is named" "/app/bin/program\` (x86_64)"
expect_contains "the build version is read" "| LC_BUILD_VERSION | macOS, minimum 13.0.0, SDK 14.0.0 |"
expect_contains "the file type is read" "| file type | executable |"
expect_contains "the dynamic linker is read" "| dynamic linker | /usr/lib/dyld |"
expect_contains "the entry is LC_MAIN" "| entry | LC_MAIN |"
expect_contains "the rpath is read" "| LC_RPATH | @loader_path/../lib |"
expect_contains "bind opcodes are named" "| fixups | LC_DYLD_INFO_ONLY opcodes |"
expect_contains "an unsigned file is unsigned" "| code signature | unsigned |"
expect_contains "thread-local variables are seen" "thread-local variables"
expect_contains "the trap and its number are shown" "| system calls in its own code | unix 4"
expect_contains "three install names are the cache's" "| shared cache | 3 of 4 libraries"
expect_contains "the umbrella is present with its versions" \
	"| 1 | load | \`/usr/lib/libSystem.B.dylib\` | 1356.0.0, 1.0.0 | present | 1356.0.0, 1.0.0 |"
expect_contains "libz is missing" "| 2 | load | \`/usr/lib/libz.1.dylib\` | 1.2.12, 1.0.0 | **missing** | - |"
expect_contains "the weak library is missing" "| 3 | weak | \`/usr/lib/libweak.dylib\` |"
expect_contains "the peer is found through the rpath" \
	"| 4 | load | \`@rpath/libpeer.dylib\` | 2.5.0, 2.0.0 | in the package | 2.5.0, 2.0.0 |"
expect_contains "a re-exported symbol names its definer" \
	"| \`_puts\` | \`/usr/lib/libSystem.B.dylib\` | no | exported by \`/usr/lib/system/libsystem_c.dylib\` |"
expect_contains "the umbrella's own symbol is exported" \
	"| \`_only_umbrella\` | \`/usr/lib/libSystem.B.dylib\` | no | exported |"
expect_contains "a symbol the root lacks is missing" \
	"| \`_gone\` | \`/usr/lib/libSystem.B.dylib\` | no | **missing** |"
expect_contains "a weak import the root lacks is missing and weak" \
	"| \`_optional\` | \`/usr/lib/libSystem.B.dylib\` | yes | **missing** |"
expect_contains "a symbol of a missing library says so" \
	"| \`_zfn\` | \`/usr/lib/libz.1.dylib\` | no | **library missing** |"
expect_contains "the peer is examined as part of the program" "/app/lib/libpeer.dylib\` (x86_64)"
expect_contains "with its own install name" "| install name | @rpath/libpeer.dylib (current 2.5.0, compatibility 2.0.0) |"
expect_contains "a symbol of the peer is exported" "| \`_peerfn\` | \`@rpath/libpeer.dylib\` | no | exported |"
expect_contains "the thread-local bootstrap binds through the re-export" "| \`__tlv_bootstrap\` |"
expect_contains "libz ranks first: one image, one symbol" "| 1 | \`/usr/lib/libz.1.dylib\` | 1 | 0 | 1 |"
expect_contains "the weak library ranks with its weak count" "| 2 | \`/usr/lib/libweak.dylib\` | 1 | 1 | 1 |"
expect_contains "the missing symbols are ranked" "| 1 | \`_gone\` | \`/usr/lib/libSystem.B.dylib\` | 1 | no |"
expect_contains "the weak missing symbol is ranked as weak" "| 2 | \`_optional\` | \`/usr/lib/libSystem.B.dylib\` | 1 | yes |"

# The full root has everything.
expect_ok "census against the full root" "$FORGE" census --sysroot "$x86/full" "$x86/app/bin/program"
expect_lacks "nothing is missing there" "**missing**"
expect_lacks "no library is missing there" "**library missing**"
expect_contains "the ranked lists are empty" "None."

# --imports missing keeps the count and drops the rows that are fine.
expect_ok "census --imports missing" "$FORGE" census --imports missing --sysroot "$x86/root" "$x86/app/bin/program"
expect_contains "the heading counts what is shown" "missing shown)"
expect_lacks "a present symbol is not listed" "| \`_puts\` |"
expect_contains "a missing one still is" "| \`_gone\` |"

# arm64: chained fixups and the linker's ad-hoc signature.
expect_ok "census arm64" "$FORGE" census --sysroot "$arm/root" "$arm/app/bin/program"
expect_contains "the architecture is named" "/app/bin/program\` (arm64)"
expect_contains "chained fixups are described" \
	"| fixups | chained fixups version 0, imports format 1 (DYLD_CHAINED_IMPORT), pointer format DYLD_CHAINED_PTR_64"
expect_contains "the page size of the chains is read" "page size 0x4000 |"
expect_contains "the linker's signature is named" "| code signature | ad-hoc, linker-signed, identifier program"
expect_contains "the hash and page size are read" "SHA-256 pages of 4096 bytes"
expect_contains "the arm64 trap is shown" "| system calls in its own code | unix 4"
expect_contains "chained imports bind through the re-export" \
	"| \`_puts\` | \`/usr/lib/libSystem.B.dylib\` | no | exported by \`/usr/lib/system/libsystem_c.dylib\` |"
expect_contains "a chained weak import is weak" "| \`_optional\` | \`/usr/lib/libSystem.B.dylib\` | yes | **missing** |"
expect_contains "a chained import of a missing library" "| \`_zfn\` | \`/usr/lib/libz.1.dylib\` | no | **library missing** |"

# A root built for the other architecture has the file and not the slice.
expect_ok "census against the other architecture's root" "$FORGE" census --sysroot "$x86/root" "$arm/app/bin/program"
expect_contains "the wrong architecture is said" "| no slice for this architecture |"
expect_contains "its symbols cannot be looked up" "| \`_puts\` | \`/usr/lib/libSystem.B.dylib\` | no | **library missing** |"

# A universal file is one section per slice, and a universal library serves both.
expect_ok "lipo the program" llvm-lipo -create "$x86/app/bin/program" "$arm/app/bin/program" -output "$dir/program-fat"
mkdir -p "$dir/fat/usr/lib/system"
expect_ok "lipo the umbrella" llvm-lipo -create "$x86/root/usr/lib/libSystem.B.dylib" \
	"$arm/root/usr/lib/libSystem.B.dylib" -output "$dir/fat/usr/lib/libSystem.B.dylib"
expect_ok "lipo the re-exported library" llvm-lipo -create "$x86/root/usr/lib/system/libsystem_c.dylib" \
	"$arm/root/usr/lib/system/libsystem_c.dylib" -output "$dir/fat/usr/lib/system/libsystem_c.dylib"
expect_ok "census of a universal file" "$FORGE" census --imports missing --sysroot "$dir/fat" "$dir/program-fat"
expect_contains "the x86_64 slice has its section" "program-fat\` (x86_64)"
expect_contains "the arm64 slice has its section" "program-fat\` (arm64)"
expect_contains "a symbol missing in both slices counts two images" "| 1 | \`_gone\` | \`/usr/lib/libSystem.B.dylib\` | 2 | no |"
expect_lacks "each slice found its own library slice" "no slice for this architecture"

# A symbolic link in the root is followed inside the root: an absolute target
# starts at the root again, as it does on the installed system.
mkdir -p "$dir/linked/usr/lib/system" "$dir/linked/real"
cp "$x86/root/usr/lib/libSystem.B.dylib" "$dir/linked/real/libSystem.B.dylib"
cp "$x86/root/usr/lib/system/libsystem_c.dylib" "$dir/linked/real/libsystem_c.dylib"
ln -s /real/libSystem.B.dylib "$dir/linked/usr/lib/libSystem.B.dylib"
ln -s ../../../real/libsystem_c.dylib "$dir/linked/usr/lib/system/libsystem_c.dylib"
expect_ok "census through symbolic links" "$FORGE" census --sysroot "$dir/linked" "$x86/app/bin/program"
expect_contains "the absolute link resolves inside the root" \
	"| 1 | load | \`/usr/lib/libSystem.B.dylib\` | 1356.0.0, 1.0.0 | present |"
expect_contains "the relative link resolves too" "exported by \`/usr/lib/system/libsystem_c.dylib\`"
ln -s libloop.dylib "$dir/linked/usr/lib/libz.1.dylib"
ln -s libz.1.dylib "$dir/linked/usr/lib/libloop.dylib"
expect_ok "census with a link loop" "$FORGE" census --sysroot "$dir/linked" "$x86/app/bin/program"
expect_contains "a link loop is a missing library" "| 2 | load | \`/usr/lib/libz.1.dylib\` | 1.2.12, 1.0.0 | **missing** |"

# --map says where an install-name prefix is on this host.
expect_ok "census with a mapped prefix" "$FORGE" census --map "/usr/lib/libz.1.dylib=$x86/full/usr/lib/libz.1.dylib" \
	--sysroot "$x86/root" "$x86/app/bin/program"
expect_contains "the mapped library is the package's" "| 2 | load | \`/usr/lib/libz.1.dylib\` | 1.2.12, 1.0.0 | in the package |"
expect_contains "its symbol is found" "| \`_zfn\` | \`/usr/lib/libz.1.dylib\` | no | exported |"

expect_ok "census with a prefix that is not whole components" "$FORGE" census --map "/usr/lib/libz=$x86/full/usr/lib/libz" \
	--sysroot "$x86/root" "$x86/app/bin/program"
expect_contains "half a file name maps nothing" "| 2 | load | \`/usr/lib/libz.1.dylib\` | 1.2.12, 1.0.0 | **missing** |"

# A library older than the compatibility version the program was linked against.
mkdir -p "$dir/old/usr/lib"
expect_ok "link an old libz" ld64.lld -arch x86_64 -platform_version macos 13.0 14.0 -dylib \
	-install_name /usr/lib/libz.1.dylib -current_version 0.9.0 -compatibility_version 0.9.0 \
	-o "$dir/old/usr/lib/libz.1.dylib" "$x86/obj/z.o"
expect_ok "census against an old library" "$FORGE" census --sysroot "$dir/old" "$x86/app/bin/program"
expect_contains "the old library is flagged" "| present | 0.9.0, 0.9.0 (**older than the compatibility version linked against**) |"

# dyld's loader chain. Each library sits where only the right answer finds it:
# libinner through the program's rpath, libown through libouter's (and its own
# @loader_path), libside from the directory of the executable.
chained=$dir/chained
mkdir -p "$chained/bin" "$chained/lib/nested/own" "$chained/deep" "$chained/side"
for part in own side inner outer; do
	expect_ok "compile lib$part" clang --target=x86_64-graphyx-macosx13.0 -O1 -Wall -Wextra -Werror -c \
		-D"LIB${part^^}" "$here/other.c" -o "$x86/obj/$part.o"
done
expect_ok "compile the chained program" clang --target=x86_64-graphyx-macosx13.0 -O1 -Wall -Wextra -Werror -c \
	-DCHAINED "$here/other.c" -o "$x86/obj/chained.o"
link=(ld64.lld -arch x86_64 -platform_version macos 13.0 14.0 -fixup_chains)
expect_ok "link libown" "${link[@]}" -dylib -install_name @rpath/libown.dylib \
	-o "$chained/lib/nested/own/libown.dylib" "$x86/obj/own.o"
expect_ok "link libside" "${link[@]}" -dylib -install_name @executable_path/../side/libside.dylib \
	-o "$chained/side/libside.dylib" "$x86/obj/side.o"
expect_ok "link libinner" "${link[@]}" -dylib -install_name @rpath/libinner.dylib \
	-o "$chained/deep/libinner.dylib" "$x86/obj/inner.o" "$chained/lib/nested/own/libown.dylib"
expect_ok "link libouter" "${link[@]}" -dylib -install_name @rpath/libouter.dylib -rpath @loader_path/own \
	-o "$chained/lib/nested/libouter.dylib" "$x86/obj/outer.o" \
	"$chained/deep/libinner.dylib" "$chained/side/libside.dylib"
expect_ok "link the chained program" "${link[@]}" -syslibroot "$x86/full" -rpath @loader_path/../lib/nested -rpath @executable_path/../deep \
	-o "$chained/bin/program" "$x86/obj/chained.o" "$chained/lib/nested/libouter.dylib" \
	"$x86/full/usr/lib/libSystem.B.dylib"
# The library is named as well: the program's answer is the one that counts.
expect_ok "census of a loader chain" "$FORGE" census --sysroot "$x86/full" \
	"$chained/lib/nested/libouter.dylib" "$chained/bin/program"
expect_contains "the program's rpath serves its library" "| \`@rpath/libinner.dylib\` | 0.0.0, 0.0.0 | in the package |"
expect_contains "@executable_path is the program's directory" \
	"| \`@executable_path/../side/libside.dylib\` | 0.0.0, 0.0.0 | in the package |"
expect_contains "an rpath's @loader_path is its holder's" "| \`@rpath/libown.dylib\` | 0.0.0, 0.0.0 | in the package |"
expect_contains "the symbol behind the chain is found" "| \`_ownfn\` | \`@rpath/libown.dylib\` | no | exported |"
expect_contains "a library says which program loads it" "| loaded by | $chained/bin/program |"
expect_lacks "nothing of the chain is missing" "**missing**"
expect_lacks "no library of the chain is unchecked" "| not checked | -"
expect_ok "census of a library without its program" "$FORGE" census --sysroot "$x86/full" "$chained/lib/nested/libouter.dylib"
expect_contains "what its program would answer is not called missing" "| \`@rpath/libinner.dylib\` | 0.0.0, 0.0.0 | not checked |"
expect_contains "nor is a path from the executable" "| \`@executable_path/../side/libside.dylib\` | 0.0.0, 0.0.0 | not checked |"

# An ad-hoc signature with entitlements, written by forge codesign.
cp "$x86/app/bin/program" "$dir/signed"
printf '<plist><dict><key>com.apple.security.get-task-allow</key><true/><key>second</key><array><dict><key>inner</key><true/></dict></array></dict></plist>' >"$dir/ent.plist"
expect_ok "sign the program" "$FORGE" codesign --identifier org.example.program --entitlements "$dir/ent.plist" "$dir/signed"
expect_ok "census of a signed file" "$FORGE" census --sysroot "$x86/root" "$dir/signed"
expect_contains "the ad-hoc signature is named" "| code signature | ad-hoc, identifier org.example.program, flags 0x2 (adhoc)"
expect_contains "the top-level entitlement keys are listed" "| entitlements | com.apple.security.get-task-allow, second |"

# A dylib is read like a program: its own install name, its re-export.
expect_ok "census of a library" "$FORGE" census --sysroot "$x86/root" "$x86/root/usr/lib/libSystem.B.dylib"
expect_contains "the file type is dylib" "| file type | dylib |"
expect_contains "its install name and versions are read" \
	"| install name | /usr/lib/libSystem.B.dylib (current 1356.0.0, compatibility 1.0.0) |"
expect_contains "its re-export is a library row" "| re-export | \`/usr/lib/system/libsystem_c.dylib\` |"

# An object file has neither bind opcodes nor chained fixups: the symbol table answers.
expect_ok "census of an object file" "$FORGE" census "$x86/obj/program.o"
expect_contains "the symbol table is the source" "| fixups | symbol table only"
expect_contains "its undefined symbols are the imports" "| \`_gone\` |"

# Without a built root the manifests say which install names the tree builds.
expect_ok "census without a root" "$FORGE" --root "$root" census "$x86/app/bin/program"
expect_contains "the comparison is named" "install names the manifests declare"
expect_contains "the umbrella is declared" "| 1 | load | \`/usr/lib/libSystem.B.dylib\` | 1356.0.0, 1.0.0 | declared by a manifest |"
expect_contains "an install name no manifest has is missing" "| 3 | weak | \`/usr/lib/libweak.dylib\` | 0.0.0, 0.0.0 | **missing** |"
expect_contains "the summary counts what was not checked" "| 4 | 1 | 10 | 1 | 8 | unsigned |"
expect_contains "symbols are not checked" "| \`_puts\` | \`/usr/lib/libSystem.B.dylib\` | no | not checked |"

# --json carries the same facts.
expect_ok "census --json" "$FORGE" census --json --sysroot "$x86/root" "$x86/app/bin/program"
expect_contains "json names the architecture" '"arch": "x86_64"'
expect_contains "json ranks the missing library" '"name": "/usr/lib/libz.1.dylib"'
expect_contains "json gives the definer" '"exported": "/usr/lib/system/libsystem_c.dylib"'
expect_contains "json gives the trap" '"number": 4'

# What is not a Mach-O file, or lies about its size, is refused with the reason.
expect_fail "an ELF file is refused" "$FORGE" census "$FORGE"
expect_contains "the refusal names the format" "E-FORMAT"
head -c 600 "$x86/app/bin/program" >"$dir/cut-commands"
expect_fail "a file cut inside its load commands is refused" "$FORGE" census "$dir/cut-commands"
expect_contains "the refusal says where" "load commands run past the end"
length=$(wc -c <"$arm/app/bin/program")
head -c "$((length - 64))" "$arm/app/bin/program" >"$dir/cut-signature"
expect_fail "a file cut inside its signature is refused" "$FORGE" census "$dir/cut-signature"
expect_contains "the refusal names the signature" "code signature"
head -c 4 "$dir/program-fat" >"$dir/cut-fat"
expect_fail "a universal header without slices is refused" "$FORGE" census "$dir/cut-fat"
expect_fail "a missing file is refused" "$FORGE" census "$dir/absent"
expect_fail "no file at all is a usage error" "$FORGE" census --json
expect_contains "the usage is printed" "usage: forge census"
expect_fail "a root that is not a directory is refused" "$FORGE" census --sysroot "$dir/absent" "$x86/app/bin/program"
# A library in the root that is not a Mach-O file is reported, not guessed at.
mkdir -p "$dir/junk/usr/lib"
printf 'not a library\n' >"$dir/junk/usr/lib/libSystem.B.dylib"
expect_ok "census against a root with a bad library" "$FORGE" census --sysroot "$dir/junk" "$x86/app/bin/program"
expect_contains "the bad file is listed with the reason" "is not a Mach-O file"
expect_contains "and counts as missing" "| 1 | load | \`/usr/lib/libSystem.B.dylib\` | 1356.0.0, 1.0.0 | **missing** |"

echo "census: $passed passed, $failed failed"
echo "census: work left in $dir"
[ "$failed" -eq 0 ]
