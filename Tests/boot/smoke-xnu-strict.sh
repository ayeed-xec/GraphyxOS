#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The boot chain without developer mode (Docs/design/BOOT-TRUST.md). Every
# other xnu boot test signs its image with developer mode and the kernel
# debugger, because it reads the kernel's serial console. This one signs with
# policy 0, the state a shipped system has: no operator arguments, no debug
# words, system integrity on, and a command line from the allow list only.
#
# xnu then writes nothing to the serial port, so the system is looked at the
# way a person would: on the screen, with Tests/boot/display/look.c. The test
# shows that
#   - the kernel collection, the trust cache and T0 start, and T0 runs as
#     /sbin/launchd to its end (exit status 42, which ends the system);
#   - the signer refuses a debug word under this policy;
#   - a trust cache and a RAM disk that the manifest does not name are refused
#     by the loader, before the kernel is started.
#
#   smoke-xnu-strict.sh [x86_64|arm64]...      (both without an argument)
#
# Tools/ci/gates.sh builds the files; XNU_KERNELCACHE, XNU_RAMDISK and
# XNU_TRUSTCACHE name them for x86_64, XNU_ARM64_* for arm64.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-xnu-strict.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD
# A socket's name is short, so it is not under $BUILD.
SOCKETS=$(mktemp -d /tmp/strict.XXXXXX)

fail() {
	echo "smoke-xnu-strict: $*" >&2
	exit 1
}

LOOK=$(mktemp -d "$BUILD/look.XXXXXX")/look
clang -std=gnu11 -O2 -Wall -Wextra -Werror -fuse-ld=lld \
	-I "$ROOT/Kernel/xnu/osfmk/console" -o "$LOOK" "$ROOT/Tests/boot/display/look.c"

paths=$(bash "$BOOT/build.sh")
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"
[[ -n "$KDIR" ]] || fail "Boot/build.sh named no build directory"

LINE='-v rd=md0'

# one ARCH
one() {
	local arch=$1 collection ramdisk trust run loader device timeout machine=() name seen=()
	case $arch in
	x86_64)
		collection=${XNU_KERNELCACHE:-$ROOT/build/xnu-boot/boot.kc}
		ramdisk=${XNU_RAMDISK:-$ROOT/build/xnu-boot/launchd}
		trust=${XNU_TRUSTCACHE:-$ROOT/build/xnu-boot/trustcache.img}
		run="run-xnu.sh"
		loader=$KDIR/BOOTX64.EFI
		device=VGA
		timeout=300
		seen=('exit status 42')
		;;
	arm64)
		collection=${XNU_ARM64_KERNELCACHE:-$ROOT/build/xnu-boot-arm64/boot.kc}
		ramdisk=${XNU_ARM64_RAMDISK:-$ROOT/build/xnu-boot-arm64/launchd}
		trust=${XNU_ARM64_TRUSTCACHE:-$(dirname "$ramdisk")/trustcache.img}
		run="run-xnu-arm64.sh"
		loader=$KDIR/BOOTAA64.EFI
		device=ramfb
		timeout=600
		machine=(--cpu cortex-a710)
		# The report of the end of init is longer than this screen: its first
		# lines, with the exit status, have moved off it by the end.
		seen=('pid 1: launchd' 'Stackshot Succeeded')
		;;
	*) fail "$arch: not x86_64 or arm64" ;;
	esac
	local tampered other
	tampered=$(dirname "$trust")/trustcache-tampered.img
	other=$(dirname "$ramdisk")/display.img
	for name in "$collection" "$ramdisk" "$trust" "$tampered" "$other"; do
		[[ -f "$name" ]] || fail "no $name (Tools/ci/gates.sh builds it)"
	done

	# The signer refuses what the loader would refuse.
	local manifest=$BUILD/$arch.manifest
	sign=("$KDIR/mkmanifest" sign --arch "$arch" --key-id 2 --seed "$KDIR/boot-key.seed"
		--kernel "$collection" --trust-cache "$trust" --ramdisk "$ramdisk" --policy 0)
	if "${sign[@]}" --command-line "$LINE debug=0x4e" --out "$BUILD/$arch-debug.manifest" \
		2>"$BUILD/$arch-debug.txt"; then
		fail "$arch: a debug word was signed without developer mode"
	fi
	grep -q 'command-line not-allowed' "$BUILD/$arch-debug.txt" ||
		fail "$arch: the signer refused for another reason: $(<"$BUILD/$arch-debug.txt")"
	echo "smoke-xnu-strict: $arch: the signer refuses a debug word"
	"${sign[@]}" --command-line "$LINE" --out "$manifest"

	# The system starts, and says so on the screen only.
	local out=$BUILD/$arch-good socket=$SOCKETS/$arch status=0 runner
	QEMU_ARGS="-device $device -qmp unix:$socket,server=on,wait=off" \
		bash "$BOOT/$run" --loader "$loader" --manifest "$manifest" \
		--kernel "$collection" --ramdisk "$ramdisk" --trustcache "$trust" \
		--out "$out" --timeout "$timeout" "${machine[@]+"${machine[@]}"}" \
		>"$BUILD/$arch-good.txt" 2>&1 &
	runner=$!
	"$LOOK" text "$socket" "$out/serial.log" "$BUILD/$arch-good.ppm" "$timeout" \
		"${seen[@]}" >"$BUILD/$arch-good-look.txt" 2>&1 || status=$?
	kill "$runner" 2>/dev/null || true
	wait "$runner" 2>/dev/null || true
	pkill -f -- "-qmp unix:$socket," 2>/dev/null || true
	if [[ $status != 0 ]]; then
		tail -n 60 "$BUILD/$arch-good-look.txt" >&2
		fail "$arch: the screen does not show T0 as /sbin/launchd and its end ($out/serial.log)"
	fi
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	for name in 'LOADER trust manifest key=0x00000002 epoch=0x0000000000000000 policy=0x0000000000000000' \
		'LOADER trust ok kernel' 'LOADER trust ok trust-cache' 'LOADER trust ok ramdisk' \
		"LOADER cmdline $LINE"; do
		grep -aFq -- "$name" "$out/serial.txt" || fail "$arch: the loader did not print: $name"
	done
	if grep -aq -e 'LOADER developer-mode' -e 'Darwin Kernel Version' "$out/serial.txt"; then
		fail "$arch: developer mode, or a kernel console on the serial port, without the policy for it"
	fi
	# The kernel was moved (BOOT-TRUST.md section 10), and without developer
	# mode the loader does not print where to.
	grep -aq 'LOADER slide choices=0x' "$out/serial.txt" ||
		fail "$arch: the loader did not choose an address for the kernel"
	# On arm64 only the virtual address is drawn, and the loader prints none.
	if [[ $arch == x86_64 ]]; then
		if grep -aq -e 'LOADER arena' -e 'LOADER placement' -e 'ebs-ok entry=' -e 'range paddr=' "$out/serial.txt"; then
			fail "$arch: the loader printed where the kernel lies without developer mode"
		fi
	fi
	echo "smoke-xnu-strict: $arch: policy 0: xnu ran T0 as /sbin/launchd to its end (on the screen: ${seen[*]})"

	# A file the manifest does not name goes no further than the loader.
	refused "$arch" trust-cache 'LOADER ERR trust trust-cache digest' "$run" "$loader" "$manifest" \
		"$collection" "$ramdisk" "$tampered" "${machine[@]+"${machine[@]}"}"
	refused "$arch" ramdisk 'LOADER ERR trust ramdisk' "$run" "$loader" "$manifest" \
		"$collection" "$other" "$trust" "${machine[@]+"${machine[@]}"}"
}

# refused ARCH NAME LINE RUN LOADER MANIFEST COLLECTION RAMDISK TRUSTCACHE [machine options]
refused() {
	local arch=$1 name=$2 want=$3 run=$4 loader=$5 manifest=$6 collection=$7 ramdisk=$8 trust=$9
	shift 9
	local out=$BUILD/$arch-$name
	bash "$BOOT/$run" --loader "$loader" --manifest "$manifest" \
		--kernel "$collection" --ramdisk "$ramdisk" --trustcache "$trust" \
		--out "$out" --timeout 120 --until 'LOADER ERR' "$@" >"$BUILD/$arch-$name.txt" 2>&1 || true
	tr -d '\000\r' <"$out/serial.log" >"$out/serial.txt"
	grep -aFq -- "$want" "$out/serial.txt" || {
		tail -n 20 "$out/serial.txt" >&2
		fail "$arch: $name: the loader did not print: $want"
	}
	if grep -aq -e 'LOADER ebs-ok' -e 'LOADER parsed' "$out/serial.txt"; then
		fail "$arch: $name: the loader went on after a refusal"
	fi
	echo "smoke-xnu-strict: $arch: $name: $want"
}

[[ $# -gt 0 ]] || set -- x86_64 arm64
for arch in "$@"; do
	one "$arch"
done
echo "smoke-xnu-strict: the chain without developer mode starts the system and refuses what it did not sign ($*)"
