#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The published callers in Security against the declarations in
# Kernel/libcc_kext/include (ADR-640). Each file of files.txt is compiled as it
# is, for macOS, against the headers in this tree. The compiler reports every
# corecrypto name that is missing and every argument that does not fit; one such
# report fails the suite. So does any other error in a file that files.txt says
# compiles, and a file that compiles although files.txt says what stops it.
#
# Headers that nobody has written yet stop a compiler at once. They are replaced
# by empty ones, and files.txt names them. shim/ has what a build generates.
# BLOCKS_CC names the compiler where clang on PATH is another one: it has to know
# Blocks, Objective-C and macOS.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
root=$(cd "$here/../../.." && pwd)
dir=${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/libcc_kext_security.XXXXXX")}
mkdir -p "$dir/link"
security=Frameworks/Security
library="$root/Kernel/libcc_kext/include"

# framework <name> <directory>...: <name/header.h>, from the first that has it
framework()
{
	local name=$1 from header
	shift
	mkdir -p "$dir/link/$name"
	for from in "$@"; do
		for header in "$root/$from"/*.h; do
			[ -e "$dir/link/$name/${header##*/}" ] || ln -s "$header" "$dir/link/$name/"
		done
	done
}
framework CoreFoundation Tests/host/libcc_kext_security/shim/CoreFoundation \
	Frameworks/CoreFoundation/Sources/CoreFoundation/{include,internalInclude}
framework Security Tests/host/libcc_kext_security/shim/Security \
	$security/header_symlinks/{macOS/Security,Security} $security/OSX/libsecurity_asn1/lib
framework CommonCrypto Libraries/libcommonCrypto/include{,/Private}
framework CommonNumerics Libraries/libcommonCrypto/include/Private
framework utilities $security/OSX/utilities
framework objc Libraries/objc4/runtime

flags=(-target arm64-graphyx-macosx26.0 -fsyntax-only -ferror-limit=0 -fno-caret-diagnostics
	-fblocks -nostdlibinc -Wno-everything -Werror=incompatible-pointer-types
	-Werror=int-conversion -Werror=implicit-function-declaration -Werror=return-type
	-Werror=excess-initializers -Werror=incompatible-function-pointer-types
	-DDEPLOYMENT_RUNTIME_SWIFT=0 -DSEC_IOS_ON_OSX=1
	-include "$here/shim/pre.h" -I"$library" -I"$here/shim" -I"$dir/link")
for path in OSX/sec/Security OSX/sec OSX/utilities OSX . keychain trust trust/trustd; do
	flags+=(-iquote "$root/$security/$path")
done
for path in Frameworks/Foundation/include $security $security/OSX $security/OSX/sec \
	$security/keychain Libraries/libclosure Libraries/libdispatch Libraries/libxpc/include \
	Libraries/libsystem_trace/include Libraries/libpthread/include{,/pthread} \
	Libraries/Libc/{include,libdarwin/h} Libraries/TargetConditionals/include \
	Libraries/CarbonHeaders Libraries/libplatform/include Libraries/libmalloc/include \
	Kernel/xnu/{libsyscall/wrappers,bsd,osfmk,iokit} Manifests/Libc/include \
	Kernel/xnu/{EXTERNAL_HEADERS,libkern} Libraries/architecture; do
	flags+=(-isystem "$root/$path")
done

# compile <file> <where> [flags]: errors in <where>.log, and in <where>.missing
# the headers that do not exist.
compile()
{
	local file=$1 where=$2 language=(-x c -std=gnu11) header line status
	shift 2
	[ "${file##*.}" != m ] || language=(-x objective-c -fobjc-arc -std=gnu11)
	mkdir -p "$where.empty"
	: >"$where.missing"
	while :; do
		status=0
		"${BLOCKS_CC:-clang}" "${flags[@]}" -isystem "$where.empty" "$@" "${language[@]}" "$root/$file" \
			>"$where.log" 2>&1 || status=$?
		header=
		while IFS= read -r line; do
			if [[ $line =~ fatal\ error:\ \'([^\']+)\'\ file\ not\ found ]]; then
				header=${BASH_REMATCH[1]}
			fi
		done <"$where.log"
		# Of corecrypto nothing may be missing, so that is an error and stays one.
		if [ -z "$header" ] || [ -e "$where.empty/$header" ] || [[ $header == corecrypto/* ]]; then
			return "$status"
		fi
		printf '%s\n' "$header" >>"$where.missing"
		mkdir -p "$where.empty/$(dirname "$header")"
		: >"$where.empty/$header"
	done
}

# ours <log>: the errors about corecrypto. Either they name something of it, or
# a note after them points into its headers.
ours()
{
	local line error=
	while IFS= read -r line; do
		if [[ $line == *' error: '* ]]; then
			error=${line#"$root/"}
			if [[ ${line#* error: } =~ \'(struct\ )?(cc[a-z0-9]*_|CC(_EC|DER|EC|ERR|RSA|AES|MODE|N|SHA)|corecrypto/) ]]; then
				printf '%s\n' "$error"
				error=
			fi
		elif [[ $line == "$library/"*' note: '* ]] && [ -n "$error" ]; then
			printf '%s\n' "$error"
			error=
		fi
	done <"$1"
}

passed=0
failed=0
check()
{
	if "${@:2}"; then
		passed=$((passed + 1))
	else
		printf 'FAIL %s\n' "$1" >&2
		failed=$((failed + 1))
	fi
}
is_empty()
{
	[ ! -s "$1" ] || { cat "$1" >&2 && false; }
}

files=()
stops=()
while read -r file stop; do
	[[ $file == \#* || -z $file ]] && continue
	files+=("$file")
	stops+=("$stop")
done <"$here/files.txt"

pids=()
for i in "${!files[@]}"; do
	compile "${files[$i]}" "$dir/$i" &
	pids+=("$!")
done
for i in "${!files[@]}"; do
	name=${files[$i]##*/}
	status=0
	wait "${pids[$i]}" || status=$?
	ours "$dir/$i.log" >"$dir/$i.ours"
	check "$name: corecrypto" is_empty "$dir/$i.ours"
	missing=$(tr '\n' ' ' <"$dir/$i.missing")
	if [ "${stops[$i]}" = - ]; then
		check "$name: compiles, but for ${missing:-nothing}" test -z "$missing"
		[ "$status" = 0 ] || cat "$dir/$i.log" >&2
		check "$name: compiles" test "$status" = 0
	else
		check "$name: stopped by $missing, files.txt has ${stops[$i]}" \
			test "$missing" = "${stops[$i]} "
		printf '%s: no corecrypto is missing; stopped by %s\n' "$name" "$missing"
	fi
done

# The suite sees what it is for: a name that is gone, and one with other
# arguments.
for change in "ccec_rfc6637_wrap_key ccec_gone" "ccec_export_pub_size ccec_cp_n"; do
	where="$dir/${change// /-}"
	printf '#include <corecrypto/ccec.h>\n#define %s\n' "$change" >"$where.h"
	compile $security/OSX/sec/Security/SecECKey.m "$where" -include "$where.h" || true
	ours "$where.log" >"$where.ours"
	check "finds $change" test -s "$where.ours"
done

printf 'libcc_kext_security: %d passed, %d failed\n' "$passed" "$failed"
[ "$failed" -eq 0 ]
