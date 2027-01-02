# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by run.sh and fuzz.sh with $root and $dir set: Apple's core as mdns_core builds
# it, the platform layer of Manifests/mDNSResponder/src, and the files of this suite.
# shellcheck disable=SC2034,SC2154
# shellcheck source=Tests/host/mdns_core/library.sh
. "$root/Tests/host/mdns_core/library.sh"
platform=$root/Manifests/mDNSResponder/src
here=$root/Tests/host/mdns_platform
mine=("$suite"/{dns,release}.c "$here"/{system_linux,rest,config,loop_check,network_check,settings_check,hosts_check}.c)
for file in "$platform"/*.c; do
	# system_linux.c stands for the one file that is for the kernel of the product, and
	# each program here has a main() of its own.
	case ${file##*/} in system_darwin.c | main.c) ;; *) mine+=("$file") ;; esac
done
flags+=(-I"$platform" -I"$here" -I"$here/include" -I"$suite" -I"$root/Services/configd/dnsinfo")

# platform_program <folder> <name> <compiler and flags>
platform_program() {
	local out=$1 name=$2 file
	local -a parts=()
	shift 2
	for file in "$out"/*.o; do
		case $file in *_check.o | "$out/$name.o") ;; *) parts+=("$file") ;; esac
	done
	"$@" -o "$out/$name" "$out/$name.o" "${parts[@]}"
}
