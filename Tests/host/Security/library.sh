# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash disable=SC2034,SC2154
#
# Security.framework's certificates on a Linux host: the sources that
# Manifests/Security builds with their patch series, on our CoreFoundation, libDER and
# CommonCrypto. Sourced with $root and $dir set, never run:
#
#   . "$root/Tests/host/Security/library.sh"
#   build "$dir/fuzz" <flags for the instrumented parts> -- <sources and flags of the program>
#
# CoreFoundation has no run loop, no formatter and no ICU here: see absent.c.

here=$root/Tests/host/Security
parts=$dir
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

# Each library has its own script and its own folder; both set $dir and $suite's names.
dir=$parts/crypto
mkdir "$dir"
# shellcheck source=Tests/host/libcommonCrypto/library.sh
. "$root/Tests/host/libcommonCrypto/library.sh" >/dev/null
crypto_ours=("${ours[@]}") crypto_theirs=("${theirs[@]}") crypto_common=("${common[@]}")
crypto_shims=("${shims[@]}") crypto_include=$dir/include
dir=$parts/der
mkdir "$dir"
# shellcheck source=Tests/host/libDER/library.sh
. "$root/Tests/host/libDER/library.sh" >/dev/null
der=("${library[@]}") der_include=$dir/include
corecrypto=$root/Kernel/libcc_kext
dir=$parts

# patched <folder> <series> [last]: applies a series, up to and with one patch.
patched() {
	local change
	while IFS= read -r change; do
		case $change in '' | '#'*) continue ;; esac
		(cd "$1" && "$dir/der/patchseries" -p1 "$2/$change") >/dev/null
		[ "$change" != "${3:-}" ] || break
	done <"$2/series"
}

# CoreFoundation without Swift. The patches after this one are for Darwin's runtimes.
mkdir -p "$dir/cf/Sources" "$dir/include" "$dir/cfinclude/_foundation_unicode"
cp -R "$root/Frameworks/CoreFoundation/Sources/CoreFoundation" "$dir/cf/Sources/"
chmod -R u+w "$dir/cf"
patched "$dir/cf" "$root/Manifests/CoreFoundation/patches" 0018-text-at-any-address.patch
cf=$dir/cf/Sources/CoreFoundation
for folder in common i18n; do
	cp "$root/Libraries/ICU/icu/icu4c/source/$folder/unicode"/*.h "$dir/cfinclude/_foundation_unicode/"
done
ln -s _foundation_unicode "$dir/cfinclude/unicode"
ln -s "$here/shim/dispatch" "$dir/cfinclude/dispatch"

# Only the folders of Security that these sources read.
security=$dir/security
for folder in OSX/sec/Security OSX/utilities OSX/libsecurity_keychain/lib OSX/libsecurity_cssm \
	header_symlinks trust keychain/headers keychain/SecureObjectSync; do
	mkdir -p "$security/$(dirname "$folder")"
	cp -R "$root/Frameworks/Security/$folder" "$security/$folder"
done
chmod -R u+w "$security"
patched "$security" "$root/Manifests/Security/patches"

# One folder with the headers of the system, as an SDK has them.
mkdir "$dir/include/security_utilities" "$dir/include/Security"
ln -s "$cf/include" "$dir/include/CoreFoundation"
ln -s "$der_include/libDER" "$dir/include/libDER"
ln -s "$crypto_include/CommonCrypto" "$dir/include/CommonCrypto"
ln -s "$crypto_include/CommonNumerics" "$dir/include/CommonNumerics"
ln -s "$corecrypto/include/corecrypto" "$dir/include/corecrypto"
ln -s "$root/Libraries/libxpc/include/xpc" "$dir/include/xpc"
ln -s "$root/Libraries/CarbonHeaders/AssertMacros.h" "$dir/include/AssertMacros.h"
ln -s "$root/Manifests/Libc/include/asl.h" "$dir/include/asl.h"
ln -s "$security/OSX/utilities/simulatecrash_assert.h" "$dir/include/security_utilities/"
ln -s "$security/trust/headers/SecAppleCorporateAnchors.h" "$dir/include/Security/"

cf_sources=()
for source in "$cf"/CF*.c "$cf"/uuid.c "$cf"/BlockRuntime/*.c; do
	case ${source##*/} in
	CFCalendar*.c | CF*Formatter.c | CFICUConverters.c | CFStringTransform.c | CFRegularExpression.c | \
		CFRunLoop.c | CFSocket*.c | CFMachPort.c | CFMessagePort.c | CFMachMessage.c | \
		CFWindowsUtilities.c | CFDateComponents.c) ;;
	*) cf_sources+=("$source") ;;
	esac
done
# The list of sources is the manifest's.
security_sources=()
security_cxx=()
while IFS= read -r source; do
	case $source in
	'sources = ['*) listing=1 ;;
	']'*) listing=0 ;;
	*'"'*)
		[ "${listing:-0}" = 1 ] || continue
		source=${source#*\"}
		source=$security/${source%%\"*}
		case $source in
		*.cpp) security_cxx+=("$source") ;;
		*) security_sources+=("$source") ;;
		esac
		;;
	esac
done <"$root/Manifests/Security/manifest.toml"

no_swift=(-DDEPLOYMENT_RUNTIME_SWIFT=0 -DDEPLOYMENT_RUNTIME_C=1 -D_GNU_SOURCE)
plain=(-g -O1 -w -fblocks -ffunction-sections -fdata-sections)
# A header that is missing must not turn into a pointer that is cut to an int.
strict=(-Werror=implicit-function-declaration -Werror=int-conversion)
security_flags=("${plain[@]}" "${strict[@]}" "${no_swift[@]}" -DNDEBUG -DSEC_IOS_ON_OSX=1 -D__LP64__=1
	-I"$here/shim" -I"$dir/include" -I"$security/header_symlinks"
	-I"$security/header_symlinks/iOS" -I"$security/header_symlinks/macOS" -I"$security/OSX"
	-I"$security/OSX/sec" -I"$security/OSX/sec/Security" -I"$security/OSX/utilities" -I"$security"
	-I"$cf/BlockRuntime/include" -include security.h)

# Block and callback types differ on purpose in CoreFoundation.
quiet=-fno-sanitize=function
cf_quiet=("$quiet" '-fno-sanitize=pointer-overflow,nonnull-attribute' -fno-sanitize-recover=alignment)

# build <output> <sanitizers for a program> <program's flags and sources>...
build() {
	local out=$1 watch=$2 flags link=$2
	shift 2
	# libFuzzer's main() belongs to the program alone.
	watch=${watch/fuzzer,/fuzzer-no-link,}
	mkdir "$out.o"
	flags=(clang "${plain[@]}" "$watch" "${cf_quiet[@]}"
		-std=gnu11 "${no_swift[@]}" -DCF_BUILDING_CF -fno-common -I"$cf/include"
		-I"$cf/internalInclude" -I"$cf/BlockRuntime/include" -I"$dir/cfinclude"
		-include "$here/shim/corefoundation.h" -include CoreFoundation_Prefix.h)
	objects "$out.o/cf" "${cf_sources[@]}"
	flags=(clang "${plain[@]}" "$watch" -fno-sanitize-recover=all "-fsanitize-ignorelist=$here/sanitize.ignore"
		-std=gnu11 -isystem "$der_include" '-D__unused=__attribute__((unused))')
	objects "$out.o/der" "${der[@]}"
	flags=(clang "$watch" "$quiet" -fno-sanitize-recover=all
		"-fsanitize-ignorelist=$here/sanitize.ignore" -std=gnu11 "${security_flags[@]}")
	objects "$out.o/security" "${security_sources[@]}" "$here/host.c"
	flags=(clang "$watch" "$quiet" -fno-sanitize-recover=all
		-std=gnu++17 -fno-exceptions -fno-rtti -Wno-c++11-narrowing "${security_flags[@]}")
	objects "$out.o/values" "${security_cxx[@]}"
	# MSan has to see every write. For the others, libcommonCrypto has its own test.
	case $watch in *memory*) ;; *) watch=-g ;; esac
	flags=(clang -O2 -g "$watch" "${crypto_common[@]}" -DCC_USERSPACE=1 -I"$corecrypto/include" "${crypto_shims[@]}")
	objects "$out.o/ours" "${crypto_ours[@]}"
	suite=$root/Tests/host/libcommonCrypto
	flags=(clang -O2 -g "$watch" "${their_flags[@]}")
	objects "$out.o/theirs" "${crypto_theirs[@]}"
	llvm-ar rcs "$out.o/crypto.a" "$out.o"/ours/*.o "$out.o"/theirs/*.o
	clang -c -o "$out.o/absent.o" "$here/absent.c"
	clang "$link" "$quiet" -fno-sanitize-recover=all -std=gnu11 "${security_flags[@]}" \
		"$@" "$out.o"/{cf,der,security,values}/*.o "$out.o/absent.o" "$out.o/crypto.a" \
		-Wl,--gc-sections -ldl -lm -lpthread -o "$out"
}
