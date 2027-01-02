#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# Boot xnu into dynamically linked programs: the root is the image that
# `forge image userland` builds (Tests/images/userland), with dyld and libSystem
# at their macOS paths. /sbin/launchd is Tests/images/userland/init.c, which runs
# hello and the memory, vector register, thread, queue, image, process and tmpfs checks one by one.
#
#   smoke-userland.sh [x86_64|arm64]...      (both without an argument)
#
# BOOT_CPUS (1 without it) is the number of processors.
# XNU_KERNELCACHE and XNU_ARM64_KERNELCACHE name the kernel collections. The image,
# userland.img, and trustcache.img, which lists every Mach-O file in it (ADR-165),
# are beside them.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-userland.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

fail() {
	echo "smoke-userland: $*" >&2
	exit 1
}

# boot ARCH PROGRAM PATTERN...: the serial log has to hold each pattern, in order. PROGRAM is
# "all", or the one program that init starts.
boot() {
	local arch=$1 program=$2 collection run timeout
	local machine=(--smp "${BOOT_CPUS:-1}")
	shift 2
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		run="run-xnu.sh"
		# CI takes 600 s, most of it in the shell's tests.
		timeout=1800
		# run-xnu.sh's model has AVX2. With the SHA extensions as well, libcc_kext has
		# vector code for every digest, and vectors.c sees whether the kernel runs it.
		# Only that program gets them: QEMU (8.2 and 10.1, validate_vex) runs the SHA
		# instructions with CR0.TS set, where a CPU takes the trap in which xnu gives a
		# thread its registers back, so a program that hashes with them and is switched
		# out gets a wrong digest now and then.
		if [[ $program = vectors ]]; then
			machine+=(--cpu "Skylake-Client,+sha-ni")
			machine+=(--boot-args "debug=0x4e serial=3 -v keepsyms=1 $program")
		fi
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		run="run-xnu-arm64.sh"
		# The leak check of the collections takes most of it.
		timeout=1800
		# QEMU's "max" has 52-bit virtual addresses, which XNU asserts
		# against in vm_sanitize.c; smoke-xnu-arm64.sh still boots on it.
		machine+=(--cpu cortex-a710)
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local from out=$BUILD/userland-$arch-$program file
	from=$(dirname "$collection")
	for file in "$collection" "$from/userland.img" "$from/trustcache.img"; do
		[[ -f "$file" ]] || fail "no $file (Tools/ci/gates.sh builds it)"
	done
	bash "$ROOT/Boot/$run" \
		--kernel "$collection" \
		--ramdisk "$from/userland.img" \
		--trustcache "$from/trustcache.img" \
		--out "$out" \
		--timeout "$timeout" \
		--nic \
		"${machine[@]}" \
		--until 'initproc failed to start'
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aE '^[a-z-]+: .*(FAIL|failed:)|^[A-Za-z0-9_.-]+:[0-9]+: failed:|^sh-suite:   stderr:|^dyld' "$out/serial.txt" >&2 || true
	# tmpfs.kext counts what a volume still holds when it goes.
	! grep -aE '^tmpfs: .* are left over' "$out/serial.txt" >&2 || fail "$arch: tmpfs lost memory"
	local prev=0 line want
	for want in "$@"; do
		line=$(grep -anE "$want" "$out/serial.txt" | head -n 1 | cut -d: -f1 || true)
		if [[ -z "$line" || "$line" -le "$prev" ]]; then
			# What the log has after the last line that was found, up to the end of the
			# program that should have printed this one: its failed checks, or how it died.
			local rest end
			rest=$(tail -n "+$((prev + 1))" "$out/serial.txt")
			end=$(grep -anE '^init: [a-z0-9-]+ (exited with|was ended by)' <<<"$rest" | head -n 1 | cut -d: -f1 || true)
			echo "smoke-userland: $arch: the serial log after line $prev:" >&2
			head -n "${end:-400}" <<<"$rest" | head -n 400 >&2 || true
			fail "$arch: the serial log lacks (or has out of order): $want"
		fi
		prev=$line
	done
	echo "smoke-userland: $arch: $(grep -acE '^init: .* exited with 0$' "$out/serial.txt") programs exited with 0"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	if [[ $arch = x86_64 ]]; then
		boot "$arch" vectors \
			'^init: begin, process 1$' \
			'^vectors: 22 checks, 0 failed$' \
			'^init: vectors exited with 0$' \
			'^init: 0 of 1 programs failed$' \
			'initproc failed to start .*\(signal 0, exit status 42 \)$'
	fi
	# On arm64 `vectors` runs among the others.
	vectors=()
	programs=32
	if [[ $arch = arm64 ]]; then
		vectors=('^vectors: 22 checks, 0 failed$' '^init: vectors exited with 0$')
		programs=33
	fi
	boot "$arch" all \
		'^BSD root: md0,' \
		'^init: begin, process 1$' \
		'^init: mount_tmpfs exited with 0$' \
		'^hello: /bin/hello was started with 3 arguments$' \
		'^init: hello exited with 0$' \
		'^hello from GRAPHYX$' \
		'^init: hello-cli exited with 0$' \
		'^memory: 14 checks, 0 failed$' \
		'^init: memory exited with 0$' \
		"${vectors[@]}" \
		'^threads: 16 checks, 0 failed$' \
		'^init: threads exited with 0$' \
		'^stack-probe: 21 checks, 0 failed$' \
		'^init: stack-probe exited with 0$' \
		'^queues: 10 checks, 0 failed$' \
		'^init: queues exited with 0$' \
		'^images: 12 checks, 0 failed$' \
		'^init: images exited with 0$' \
		'^processes: 12 checks, 0 failed$' \
		'^init: processes exited with 0$' \
		'^tmpfs: [0-9]+ checks, 0 failed$' \
		'^init: tmpfs exited with 0$' \
		'^sh-ok$' \
		'^init: sh exited with 0$' \
		'^shell-edit: 8 checks, 0 failed$' \
		'^init: shell-edit exited with 0$' \
		'^job-control: [0-9]+ checks, 0 failed$' \
		'^init: job-control exited with 0$' \
		'^sh-suite: [0-9]+ tests, 0 failed, [0-9]+ skipped$' \
		'^init: sh-suite exited with 0$' \
		'^locale: [0-9]+ checks, 0 failed$' \
		'^init: locale exited with 0$' \
		'^commands: [0-9]+ checks, 0 failed$' \
		'^init: commands exited with 0$' \
		'^commoncrypto: [0-9]+ checks, 0 failed$' \
		'^init: commoncrypto exited with 0$' \
		'^corefoundation: [0-9]+ checks, 0 failed$' \
		'^init: corefoundation exited with 0$' \
		'^objc: [0-9]+ checks, 0 failed$' \
		'^init: objc exited with 0$' \
		'^bridge: [0-9]+ checks, 0 failed$' \
		'^init: bridge exited with 0$' \
		'^foundation-cf: [0-9]+ checks, 0 failed$' \
		'^init: foundation-cf exited with 0$' \
		'^foundation: [0-9]+ checks, 0 failed$' \
		'^init: foundation exited with 0$' \
		'^en0: [0-9]+ checks, 0 failed$' \
		'^init: en0 exited with 0$' \
		'^en0-denied: [0-9]+ checks, 0 failed$' \
		'^init: en0-denied exited with 0$' \
		'^collections: [0-9]+ checks, 0 failed$' \
		'^collections, freed memory overwritten: [0-9]+ checks, 0 failed$' \
		'^init: collections exited with 0$' \
		'^security: [0-9]+ checks, 0 failed$' \
		'^init: security exited with 0$' \
		'^system-version: 5 checks, 0 failed$' \
		'^init: system-version exited with 0$' \
		'^signposts: 12 checks, 0 failed$' \
		'^init: signposts exited with 0$' \
		'^kernel-version: Darwin 25\.5\.0$' \
		'^kernel-version: 9 checks, 0 failed$' \
		'^init: kernel-version exited with 0$' \
		'^quartzcore: [0-9]+ checks, 0 failed$' \
		'^init: quartzcore exited with 0$' \
		'^coregraphics: [0-9]+ checks, 0 failed$' \
		'^init: coregraphics exited with 0$' \
		'^fontservices: [0-9]+ checks, 0 failed$' \
		'^init: fontservices exited with 0$' \
		'^version-file: Version 26\.5 \(Build 25F71\)$' \
		'^version-file: 11 checks, 0 failed$' \
		'^init: version-file exited with 0$' \
		"^init: 0 of $programs programs failed\$" \
		'initproc failed to start .*\(signal 0, exit status 42 \)$'
done
echo "smoke-userland: dynamically linked programs ran on xnu ($*)"
