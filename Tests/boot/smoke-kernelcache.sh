#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# WP1.10: a boot collection boots. The `kernelcache` builder (Tools/kernelcache,
# ADR-84) wraps the Mach-O test kernel and a kext bundle in the x86_64
# collection layout (design-kernel-collection.md 8) and image.sh puts that
# collection where the kernel goes, so this proves the writer, the loader's
# fileset walk (kernel and kext members) and the relocation of the member's
# segments all agree on the same bytes.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BOOT=$ROOT/Boot
# Each run builds into its own directory under the generated build/ tree
# (AGENTS.md); Boot's scripts follow BOOT_BUILD_DIR.
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	BUILD=$BOOT_BUILD_DIR
	mkdir -p "$BUILD"
else
	mkdir -p "$ROOT/build"
	BUILD=$(mktemp -d "$ROOT/build/boot-smoke-kernelcache.XXXXXX")
fi
export BOOT_BUILD_DIR=$BUILD

for tool in qemu-system-x86_64 ld64.lld cargo; do
	command -v "$tool" >/dev/null 2>&1 || {
		echo "smoke-kernelcache: $tool not installed" >&2
		exit 1
	}
done
OVMF_DIR=${OVMF_DIR:-/usr/share/OVMF}
[[ -f "$OVMF_DIR/OVMF_CODE.fd" || -f "$OVMF_DIR/OVMF_CODE_4M.fd" ]] || {
	echo "smoke-kernelcache: no OVMF firmware in $OVMF_DIR (ovmf package not installed yet)" >&2
	exit 1
}

paths=$(bash "$BOOT/build.sh")
KDIR=""
while IFS= read -r line; do
	if [[ $line == build=* ]]; then
		KDIR=${line#build=}
		break
	fi
done <<<"$paths"

KC_BIN=$BUILD/kernelcache
cargo build -q --manifest-path "$ROOT/Tools/kernelcache/Cargo.toml" --target-dir "$BUILD/cargo"
cp "$BUILD/cargo/debug/kernelcache" "$KC_BIN"

bundle=$BUILD/TestKext.kext
mkdir -p "$bundle/Contents/MacOS"
cp "$KDIR/testkext-macho" "$bundle/Contents/MacOS/testkext"
cat >"$bundle/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleIdentifier</key>
	<string>org.graphyx.testkext</string>
	<key>CFBundleName</key>
	<string>testkext</string>
	<key>CFBundleExecutable</key>
	<string>testkext</string>
	<key>CFBundlePackageType</key>
	<string>KEXT</string>
	<key>CFBundleVersion</key>
	<string>1.0</string>
	<key>OSBundleCompatibleVersion</key>
	<string>1.0</string>
</dict>
</plist>
PLIST

"$KC_BIN" -o "$BUILD/collection" --kernel "$KDIR/testkernel-macho" "$bundle"

bash "$BOOT/image.sh" \
	--loader "$KDIR/BOOTX64.EFI" \
	--kernelcache "$BUILD/collection" \
	--ovmf-dir "$OVMF_DIR" \
	--output "$BUILD/esp-kernelcache.img"

bash "$BOOT/run.sh" \
	--entry xnu \
	--kernelcache \
	--image "$BUILD/esp-kernelcache.img" \
	--log "$BUILD/serial-kernelcache.log" \
	--ovmf-dir "$OVMF_DIR" \
	--mem 6G

placement=$(grep -a -o 'LOADER image=0x[0-9a-f]* handoff32=0x[0-9a-f]*' "$BUILD/serial-kernelcache.log") || {
	echo "smoke-kernelcache: the loader did not report where it ran" >&2
	exit 1
}
image=${placement#*image=0x}
image=${image%% *}
if ((16#$image < 0x100000000)); then
	echo "smoke-kernelcache: the loader ran below 4 GB ($placement)" >&2
	exit 1
fi

grep -aq 'LOADER kernel \\system\\kernelcache' "$BUILD/serial-kernelcache.log" || {
	printf '%s\n' 'smoke-kernelcache: the loader did not open \system\kernelcache' >&2
	exit 1
}
grep -aq 'LOADER fileset com.apple.kernel' "$BUILD/serial-kernelcache.log" || {
	echo "smoke-kernelcache: the loader did not report walking the collection's fileset" >&2
	exit 1
}
# The kext's pointers are chained in the file (BOOT-TRUST.md section 10): the
# test kernel walks the chains as xnu does before it calls the kext.
grep -aqE 'KCHAIN places=0x0*[1-9a-f][0-9a-f]*$' <(tr -d '\r' <"$BUILD/serial-kernelcache.log") || {
	echo "smoke-kernelcache: the test kernel walked no chained place" >&2
	exit 1
}
grep -aq 'TESTKERNEL kc kext-start-ok' "$BUILD/serial-kernelcache.log" || {
	echo "smoke-kernelcache: the test kernel did not start the kext" >&2
	exit 1
}
grep -aq 'LOADER fileset kexts=0x00000001' "$BUILD/serial-kernelcache.log" || {
	echo "smoke-kernelcache: the loader did not find the kext beside the kernel" >&2
	exit 1
}
grep -aqE 'LOADER kc hdr=0x[0-9a-f]+ members=0x00000002' "$BUILD/serial-kernelcache.log" || {
	echo "smoke-kernelcache: the loader did not map the collection header at K_end" >&2
	exit 1
}

bash "$BOOT/expect-probe.sh" "$BUILD/serial-kernelcache.log" smoke-kernelcache \
	"revision-version-efimode-mmap-kaddr-ksize-physmem-bootmem-pci" x86_64-xnu-kc

echo "smoke-kernelcache: collection booted ($placement)"
