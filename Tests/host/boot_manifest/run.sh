#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The boot manifest on the host (Docs/design/BOOT-TRUST.md): the loader's
# verifier and policy rules with address and undefined sanitizers, a fuzzer,
# and Boot/mkmanifest checked against the verifier.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
out="${BUILD_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/boot_manifest.XXXXXX")}"
mkdir -p "$out"

library="$root/Kernel/libcc_kext"
loader="$root/Boot/loader"
crypto=("$library/src/ecc/ed25519.c" "$library/src/ecc/ed25519_field.c" "$library/src/cpu/probe.c")
while IFS= read -r line; do crypto+=("$line"); done < <(find "$library/src/digest" "$library/src/misc" -name '*.c' | sort)
. "$root/Tests/host/libcc_kext_units.sh"
while IFS= read -r line; do crypto+=("$line"); done < <(cc_accel_units "$library")

warn=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wshadow -Wconversion
	-Wpointer-arith -Wstrict-prototypes -Wmissing-prototypes)
san=("-fsanitize=address,undefined" -fno-sanitize-recover=all)
inc=(-I "$loader" -I "$library/include")

# The library is built once, without the warnings its own suites hold it to.
objects=()
for unit in "${crypto[@]}"; do
	object="$out/lib${#objects[@]}-$(basename "$unit" .c).o"
	clang -std=gnu11 -g -O1 "${san[@]}" -I "$library/include" -c "$unit" -o "$object"
	objects+=("$object")
done

echo "boot_manifest: building with clang -Werror, ASan+UBSan"
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -o "$out/check" \
	"$here/check.c" "$loader/manifest.c" "$loader/policy.c" "$loader/epoch.c" "${objects[@]}"

echo "boot_manifest: building and running the fuzzer"
if clang "${warn[@]}" "${inc[@]}" -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	-o "$out/fuzz-libfuzzer" "$here/fuzz.c" "$loader/manifest.c" "$loader/policy.c" \
	"${objects[@]}" >/dev/null 2>&1; then
	echo "boot_manifest: running libFuzzer (5 seconds)"
	"$out/fuzz-libfuzzer" -max_total_time=5 -max_len=4200 >/dev/null 2>&1
else
	echo "boot_manifest: libFuzzer runtime unavailable; standalone sanitizer fuzz"
fi
clang "${warn[@]}" "${san[@]}" "${inc[@]}" -DFUZZ_STANDALONE -o "$out/fuzz" \
	"$here/fuzz.c" "$loader/manifest.c" "$loader/policy.c" "${objects[@]}"
"$out/fuzz"

echo "boot_manifest: mkmanifest against the verifier"
BUILD_DIR="$out/tool" "$root/Boot/mkmanifest/build.sh" >/dev/null
tool="$out/tool/mkmanifest"
printf 'kernel bytes' >"$out/kernel"
printf 'trust cache bytes' >"$out/trust"
printf 'ramdisk bytes' >"$out/ramdisk"

"$tool" keygen --seed "$out/build.seed" --public "$out/build.pub" --header "$out/boot_build_key.h"
grep -q '^#define BOOT_BUILD_PUBLIC_KEY {0x' "$out/boot_build_key.h"

"$tool" sign --arch x86_64 --key-id 2 --seed "$out/build.seed" --epoch 3 --policy 0x5 \
	--command-line "debug=0x14e serial=3" --kernel "$out/kernel" --trust-cache "$out/trust" \
	--ramdisk "$out/ramdisk" --out "$out/developer.manifest"
"$out/check" "$out/developer.manifest" "$out/build.pub" x86_64 "$out/kernel" "$out/trust" "$out/ramdisk" |
	grep -qx 'accepted key=2 epoch=3 policy=0x5 line=debug=0x14e serial=3'

"$tool" sign --arch arm64 --key-id 1 --seed "$out/build.seed" --epoch 9 \
	--command-line "rd=md0 -v" --kernel "$out/kernel" --ramdisk "$out/ramdisk" \
	--out "$out/strict.manifest"
"$out/check" "$out/strict.manifest" "$out/build.pub" arm64 "$out/kernel" - "$out/ramdisk" |
	grep -qx 'accepted key=1 epoch=9 policy=0x0 line=rd=md0 -v'

# A file changed after signing, and another machine type.
printf 'kernel byteS' >"$out/kernel.altered"
refusal()
{
	local want=$1 said
	shift
	if said=$("$out/check" "$@"); then
		echo "boot_manifest: accepted, expected: $want" >&2
		exit 1
	fi
	[ "$said" = "$want" ] || {
		echo "boot_manifest: said '$said', expected '$want'" >&2
		exit 1
	}
}
refusal 'refused kernel digest' "$out/strict.manifest" "$out/build.pub" arm64 "$out/kernel.altered"
refusal 'refused manifest architecture' "$out/strict.manifest" "$out/build.pub" x86_64 "$out/kernel"

# The tool refuses to sign what the loader would refuse to boot.
refused()
{
	if "$tool" sign --arch x86_64 --seed "$out/build.seed" --kernel "$out/kernel" \
		--out "$out/refused.$1.manifest" "${@:2}" 2>"$out/refused.$1.log"; then
		echo "boot_manifest: mkmanifest signed case $1" >&2
		exit 1
	fi
	[ ! -e "$out/refused.$1.manifest" ]
}
refused 1 --key-id 1 --policy 0x1
refused 2 --key-id 1 --command-line "debug=0x14e"
refused 3 --key-id 2 --policy 0x4
refused 4 --key-id 2 --policy 0x1 --command-line "debug=0x14e"
refused 5 --key-id 2 --policy 0x41
refused 6 --key-id 3
echo "boot_manifest: mkmanifest agrees with the verifier"

"$out/check"
