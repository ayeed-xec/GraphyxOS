# shellcheck shell=bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Sourced by run.sh with $root and $dir set: the daemon as the product builds it, except
# that system_linux.c and around_linux.c stand for xnu, launchd and configd, and the
# program of the test with Apple's client library.
# shellcheck disable=SC2034,SC2154
# shellcheck source=Tests/host/mdns_platform/library.sh
. "$root/Tests/host/mdns_platform/library.sh"
daemon=$root/Tests/host/mdns_daemon
mine=("$here"/{system_linux,config}.c "$suite/dns.c" "$daemon"/{around_linux,daemon_check}.c)
for file in "$platform"/*.c; do
	[ "${file##*/}" = system_darwin.c ] || mine+=("$file")
done
