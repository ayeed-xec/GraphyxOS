#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
set -euo pipefail
# Like the run scripts: a redirect never truncates an existing file.
set -C

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# Every run builds into a fresh directory, never over an earlier run's
# outputs (AGENTS.md): inside BOOT_BUILD_DIR when it is set, so several runs
# (one per smoke) can share it, else under the generated build/ tree. The
# paths printed at the end name it.
if [[ -n "${BOOT_BUILD_DIR:-}" ]]; then
	mkdir -p "$BOOT_BUILD_DIR"
	BUILD=$(mktemp -d "$BOOT_BUILD_DIR/build.XXXXXX")
else
	mkdir -p "$ROOT/../build"
	BUILD=$(mktemp -d "$ROOT/../build/boot.XXXXXX")
fi

HOST_CFLAGS=(-O2 -Wall -Wextra -Werror)
if [[ ! -x "$BUILD/mkfat" || "$ROOT/mkfat/mkfat.c" -nt "$BUILD/mkfat" ]]; then
	clang "${HOST_CFLAGS[@]}" -o "$BUILD/mkfat" "$ROOT/mkfat/mkfat.c"
fi
if [[ ! -x "$BUILD/elf2pe" || "$ROOT/elf2pe/elf2pe.c" -nt "$BUILD/elf2pe" ]]; then
	clang "${HOST_CFLAGS[@]}" -o "$BUILD/elf2pe" "$ROOT/elf2pe/elf2pe.c"
fi
if [[ ! -x "$BUILD/mkkernel" || "$ROOT/mkkernel/mkkernel.c" -nt "$BUILD/mkkernel" ]]; then
	clang "${HOST_CFLAGS[@]}" -o "$BUILD/mkkernel" "$ROOT/mkkernel/mkkernel.c"
fi

# The boot chain (Docs/design/BOOT-TRUST.md): mkmanifest signs the manifests
# of this build's images, with a key drawn for this build alone. Its seed stays
# in this run's directory; the loaders below are built with its public half.
BUILD_DIR="$BUILD" "$ROOT/mkmanifest/build.sh" >/dev/null
# A build directory that is used again keeps the key it has.
if [[ ! -f "$BUILD/boot-key.seed" ]]; then
	"$BUILD/mkmanifest" keygen --seed "$BUILD/boot-key.seed" --public "$BUILD/boot-key.pub" \
		--header "$BUILD/boot_build_key.h"
fi

# The loader's Ed25519 and SHA-2 are Kernel/libcc_kext's units, compiled here
# from where they are (ADR-816), freestanding: no kernel and no C library.
# They bring their own vector code and ask for it themselves, so they get
# -mno-implicit-float where the loader's own units get no vector registers.
CC_LIBRARY="$ROOT/../Kernel/libcc_kext"
CC_UNITS=(ecc/ed25519 ecc/ed25519_field digest/sha2 digest/ccdigest digest/sha2_shani
	misc/cc_misc cpu/probe glue/mem_primitives)
CC_CFLAGS=(-ffreestanding -fno-builtin -fno-stack-protector -fno-stack-check -O2
	-mno-implicit-float -DCCGLUE_FREESTANDING=1 -I"$CC_LIBRARY/include")
TRUST_CFLAGS=(-DBOOT_HAVE_BUILD_KEY=1 -I"$BUILD" -I"$CC_LIBRARY/include")
# No production key exists. A test of the production rules asks for a test key
# in that slot with BOOT_TEST_PRODUCTION_KEY=1; the loader reports it as a test
# key (/chosen/boot-policy test-keys), and its seed stays in this directory.
if [[ "${BOOT_TEST_PRODUCTION_KEY:-0}" == 1 ]]; then
	if [[ ! -f "$BUILD/boot-test-production.seed" ]]; then
		"$BUILD/mkmanifest" keygen --seed "$BUILD/boot-test-production.seed" \
			--public "$BUILD/boot-test-production.pub" \
			--header "$BUILD/boot_production_key.h" --name BOOT_PRODUCTION_PUBLIC_KEY
	fi
	TRUST_CFLAGS+=(-DBOOT_HAVE_PRODUCTION_KEY=1)
fi

UEFI_TARGET=x86_64-pc-windows-gnu
UEFI_CFLAGS=(
	--target="$UEFI_TARGET"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mno-red-zone
	-mno-mmx
	-mno-sse
	-mno-sse2
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

for src in main elf macho memmap util dtree acpi pci cmdline video placement runtime rng tsc slide \
	manifest policy keys epoch; do
	clang "${UEFI_CFLAGS[@]}" "${TRUST_CFLAGS[@]}" -c "$ROOT/loader/$src.c" -o "$BUILD/loader-$src.obj"
done
for unit in "${CC_UNITS[@]}"; do
	clang --target="$UEFI_TARGET" -mno-red-zone "${CC_CFLAGS[@]}" \
		-c "$CC_LIBRARY/src/$unit.c" -o "$BUILD/loader-cc-${unit##*/}.obj"
done
clang --target="$UEFI_TARGET" -c "$ROOT/loader/handoff.S" -o "$BUILD/loader-handoff.obj"

# OVMF loads the loader at its preferred base, 0x140000000, when there is RAM
# above 4 GB; a 32-bit absolute relocation would be truncated there (BUG-13).
if llvm-objdump -r "$BUILD"/loader-*.obj | grep -w IMAGE_REL_AMD64_ADDR32; then
	echo "build.sh: the x86_64 loader holds 32-bit absolute relocations (above)" >&2
	exit 1
fi

needs_link=0
[[ ! -f "$BUILD/BOOTX64.EFI" ]] && needs_link=1
for obj in "$BUILD"/loader-*.obj; do
	[[ "$obj" -nt "$BUILD/BOOTX64.EFI" ]] && needs_link=1
done
if [[ "$needs_link" == 1 ]]; then
	lld-link -out:"$BUILD/BOOTX64.EFI" \
		-subsystem:efi_application \
		-entry:efi_main \
		-nodefaultlib \
		-filealign:4096 \
		"$BUILD"/loader-*.obj
fi

KTARGET=x86_64-graphyx
K_CFLAGS=(--target="$KTARGET"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mno-red-zone
	-mno-mmx
	-mno-sse
	-mno-sse2
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

clang "${K_CFLAGS[@]}" -c "$ROOT/testkernel/kernel.c" -o "$BUILD/tk-kernel.o"
clang "${K_CFLAGS[@]}" -c "$ROOT/loader/util.c" -o "$BUILD/tk-util.o"
clang --target="$KTARGET" -c "$ROOT/testkernel/start.S" -o "$BUILD/tk-start.o"

kernel_needs_link=0
[[ ! -f "$BUILD/testkernel.elf" ]] && kernel_needs_link=1
for obj in "$BUILD"/tk-*.o; do
	[[ "$obj" -nt "$BUILD/testkernel.elf" ]] && kernel_needs_link=1
done
[[ "$ROOT/testkernel/kernel.ld" -nt "$BUILD/testkernel.elf" ]] && kernel_needs_link=1
if [[ "$kernel_needs_link" == 1 ]]; then
	ld.lld -T "$ROOT/testkernel/kernel.ld" -nostdlib -static \
		-o "$BUILD/testkernel.elf" "$BUILD/tk-start.o" "$BUILD/tk-kernel.o" "$BUILD/tk-util.o"
fi

# The x86_64 Mach-O test kernel is linked like XNU (S02, S04): high half at
# 0xffffff8000200000, entered through LC_UNIXTHREAD. ld64.lld can do neither,
# so it links at 0 and mkkernel moves the image (Boot/mkkernel/mkkernel.c).
read -r MACHO_VERSION <"$ROOT/../Tools/forge/deployment-version"
MACHO_TARGET=x86_64-graphyx-macosx$MACHO_VERSION
TK_KERNEL_BASE=0xffffff8000000000
TK_IMAGE_BASE=0xffffff8000200000
TK_IMAGE_PA=$(printf '0x%x' $((TK_IMAGE_BASE - TK_KERNEL_BASE)))
M64_CFLAGS=(--target="$MACHO_TARGET"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mgeneral-regs-only
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
	-DKERNEL_VBASE="${TK_KERNEL_BASE}ull"
	-DIMAGE_PA="$TK_IMAGE_PA"
)

clang "${M64_CFLAGS[@]}" -c "$ROOT/testkernel/kernel.c" -o "$BUILD/tk-macho-kernel.o"
clang "${M64_CFLAGS[@]}" -c "$ROOT/loader/util.c" -o "$BUILD/tk-macho-util.o"
# Moving the image is sound only if the C code reaches every address
# relative to %rip: an absolute relocation, or a GOT or TLV slot the linker
# fills in, would keep the link address.
if llvm-objdump -r "$BUILD/tk-macho-kernel.o" "$BUILD/tk-macho-util.o" |
	grep -wE 'X86_64_RELOC_(UNSIGNED|GOT|GOT_LOAD|TLV)'; then
	echo "build.sh: the Mach-O test kernel's C code holds absolute or GOT relocations (above)" >&2
	exit 1
fi
clang --target="$MACHO_TARGET" -DIMAGE_PA="$TK_IMAGE_PA" \
	-c "$ROOT/testkernel/start-macho.S" -o "$BUILD/tk-macho-start.o"

# The kernel member's symbol sets (design-kernel-collection.md 2.5): the
# collection writer reads __LINKINFO,__symbolsets for the prelink's symbol
# information and requires it on the kernel member.
TK_SYMBOLSETS="$BUILD/testkernel-symbolsets.plist"
if [[ ! -f "$TK_SYMBOLSETS" ]]; then
	cat >"$TK_SYMBOLSETS" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>SymbolsSets</key>
	<array>
		<dict>
			<key>CFBundleIdentifier</key>
			<string>org.graphyx.testkernel.kpi</string>
			<key>CFBundleVersion</key>
			<string>1.0</string>
			<key>OSBundleCompatibleVersion</key>
			<string>1.0</string>
			<key>Symbols</key>
			<array>
				<dict>
					<key>SymbolName</key>
					<string>_kmain</string>
				</dict>
			</array>
		</dict>
	</array>
</dict>
</plist>
PLIST
fi

macho_needs_link=0
[[ ! -f "$BUILD/testkernel-macho" ]] && macho_needs_link=1
for input in "$BUILD"/tk-macho-*.o "$BUILD/mkkernel" "$TK_SYMBOLSETS"; do
	[[ "$input" -nt "$BUILD/testkernel-macho" ]] && macho_needs_link=1
done
if [[ "$macho_needs_link" == 1 ]]; then
	ld64.lld -arch x86_64 -e _start -pagezero_size 0 -no_pie -headerpad 0x400 \
		-platform_version macos "$MACHO_VERSION" "$MACHO_VERSION" -no_fixup_chains \
		-sectcreate __LINKINFO __symbolsets "$TK_SYMBOLSETS" \
		-o "$BUILD/testkernel-macho.linked" \
		"$BUILD/tk-macho-start.o" "$BUILD/tk-macho-kernel.o" "$BUILD/tk-macho-util.o"
	"$BUILD/mkkernel" "$BUILD/testkernel-macho.linked" "$BUILD/testkernel-macho" "$TK_IMAGE_BASE"
fi

# WP1.10: a kext to sit beside the kernel in a boot collection. It carries a
# kmod_info and is linked as a static bundle; mkkernel gives it the
# MH_KEXT_BUNDLE filetype the collection's member rule requires.
clang --target="$MACHO_TARGET" -ffreestanding -fno-builtin -O2 -Wall -Wextra -Werror \
	-c "$ROOT/testkernel/kext.c" -o "$BUILD/tk-kext.o"
kext_needs_link=0
[[ ! -f "$BUILD/testkext-macho" ]] && kext_needs_link=1
for input in "$BUILD/tk-kext.o" "$BUILD/mkkernel"; do
	[[ "$input" -nt "$BUILD/testkext-macho" ]] && kext_needs_link=1
done
if [[ "$kext_needs_link" == 1 ]]; then
	ld64.lld -arch x86_64 -bundle -platform_version macos \
		"$MACHO_VERSION" "$MACHO_VERSION" -no_fixup_chains \
		-o "$BUILD/testkext-macho.linked" "$BUILD/tk-kext.o"
	"$BUILD/mkkernel" --kext "$BUILD/testkext-macho.linked" "$BUILD/testkext-macho"
fi

# The arm64 Mach-O test kernel takes the same shape with the arm64 slide rule
# (S04, kernelimg.h): high half at 0xfffffe0000200000, which is 0x60200000 physical, in
# QEMU virt's RAM. The
# kernel runs with the MMU off at that physical address, as the loader hands
# it over, so every reference has to be PC-relative as well.
TK_A64_MACHO_BASE=0xfffffe0000200000
A64_M64_CFLAGS=(--target=aarch64-graphyx-macosx"$MACHO_VERSION"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mgeneral-regs-only
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
	-DKERNEL_VBASE=0xfffffdffa0000000ull
)

clang "${A64_M64_CFLAGS[@]}" -c "$ROOT/testkernel/kernel.c" -o "$BUILD/tk-a64macho-kernel.o"
clang "${A64_M64_CFLAGS[@]}" -c "$ROOT/loader/util-arm64.c" -o "$BUILD/tk-a64macho-util.o"
# Same rule as the x86_64 kernel: an absolute relocation, a GOT slot or a TLV
# slot the linker fills in would keep the link address and break the move.
if llvm-objdump -r "$BUILD/tk-a64macho-kernel.o" "$BUILD/tk-a64macho-util.o" |
	grep -wE 'ARM64_RELOC_(UNSIGNED|GOT_LOAD_PAGE21|GOT_LOAD_PAGEOFF12|POINTER_TO_GOT|TLVP_LOAD_PAGE21|TLVP_LOAD_PAGEOFF12)'; then
	echo "build.sh: the arm64 Mach-O test kernel's C code holds absolute or GOT relocations (above)" >&2
	exit 1
fi
clang --target=aarch64-graphyx-macosx"$MACHO_VERSION" \
	-c "$ROOT/testkernel/start-macho-arm64.S" -o "$BUILD/tk-a64macho-start.o"

a64macho_needs_link=0
[[ ! -f "$BUILD/testkernel-macho-a64" ]] && a64macho_needs_link=1
for input in "$BUILD"/tk-a64macho-*.o "$BUILD/mkkernel"; do
	[[ "$input" -nt "$BUILD/testkernel-macho-a64" ]] && a64macho_needs_link=1
done
if [[ "$a64macho_needs_link" == 1 ]]; then
	# ld64.lld sets MH_PIE on arm64 and ignores -no_pie; mkkernel clears it
	# once it has moved the image. The larger header pad holds the 288-byte
	# ARM_THREAD_STATE64 LC_UNIXTHREAD that replaces LC_MAIN.
	ld64.lld -arch arm64 -e _start -pagezero_size 0 -headerpad 0x800 \
		-platform_version macos "$MACHO_VERSION" "$MACHO_VERSION" -no_fixup_chains \
		-o "$BUILD/testkernel-macho-a64.linked" \
		"$BUILD/tk-a64macho-start.o" "$BUILD/tk-a64macho-kernel.o" "$BUILD/tk-a64macho-util.o"
	"$BUILD/mkkernel" "$BUILD/testkernel-macho-a64.linked" "$BUILD/testkernel-macho-a64" "$TK_A64_MACHO_BASE"
fi

# The arm64 kext member: the same source, linked for the arch it sits beside.
clang --target=aarch64-graphyx-macosx"$MACHO_VERSION" -ffreestanding -fno-builtin \
	-O2 -Wall -Wextra -Werror -c "$ROOT/testkernel/kext.c" -o "$BUILD/tk-kext-a64.o"
a64kext_needs_link=0
[[ ! -f "$BUILD/testkext-macho-a64" ]] && a64kext_needs_link=1
[[ "$BUILD/tk-kext-a64.o" -nt "$BUILD/testkext-macho-a64" ]] && a64kext_needs_link=1
if [[ "$a64kext_needs_link" == 1 ]]; then
	ld64.lld -arch arm64 -bundle -platform_version macos \
		"$MACHO_VERSION" "$MACHO_VERSION" -no_fixup_chains \
		-o "$BUILD/testkext-macho-a64" "$BUILD/tk-kext-a64.o"
fi

A64_UEFI_TARGET=aarch64-pc-windows-gnu
A64_UEFI_CFLAGS=(
	--target="$A64_UEFI_TARGET"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mgeneral-regs-only
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

for src in main elf macho memmap util-arm64 dtree acpi pci cmdline video placement fdt adt-arm64 nvram cpu-arm64 rng slide \
	manifest policy keys epoch; do
	clang "${A64_UEFI_CFLAGS[@]}" "${TRUST_CFLAGS[@]}" -c "$ROOT/loader/$src.c" -o "$BUILD/a64-loader-$src.o"
done
for unit in "${CC_UNITS[@]}" arch/arm64/sha256_ce arch/arm64/sha512_ce; do
	clang --target="$A64_UEFI_TARGET" "${CC_CFLAGS[@]}" \
		-c "$CC_LIBRARY/src/$unit.c" -o "$BUILD/a64-loader-cc-${unit##*/}.o"
done
clang --target="$A64_UEFI_TARGET" -c "$ROOT/loader/handoff-arm64.S" -o "$BUILD/a64-loader-handoff.o"
clang --target="$A64_UEFI_TARGET" -c "$ROOT/loader/cpu-stub-arm64.S" -o "$BUILD/a64-loader-cpu-stub.o"

a64_needs_link=0
[[ ! -f "$BUILD/BOOTAA64.EFI" ]] && a64_needs_link=1
for obj in "$BUILD"/a64-loader-*.o; do
	[[ "$obj" -nt "$BUILD/BOOTAA64.EFI" ]] && a64_needs_link=1
done
if [[ "$a64_needs_link" == 1 ]]; then
	lld-link -out:"$BUILD/BOOTAA64.EFI" \
		-subsystem:efi_application \
		-entry:efi_main \
		-nodefaultlib \
		-filealign:4096 \
		"$BUILD"/a64-loader-*.o
fi

A64_KTARGET=aarch64-graphyx
A64_K_CFLAGS=(--target="$A64_KTARGET"
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mgeneral-regs-only
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

clang "${A64_K_CFLAGS[@]}" -c "$ROOT/testkernel/kernel.c" -o "$BUILD/a64-tk-kernel.o"
clang "${A64_K_CFLAGS[@]}" -c "$ROOT/loader/util-arm64.c" -o "$BUILD/a64-tk-util-arm64.o"
clang --target="$A64_KTARGET" -c "$ROOT/testkernel/start-arm64.S" -o "$BUILD/a64-tk-start.o"

a64_kernel_needs_link=0
[[ ! -f "$BUILD/testkernel-a64.elf" ]] && a64_kernel_needs_link=1
for obj in "$BUILD"/a64-tk-*.o; do
	[[ "$obj" -nt "$BUILD/testkernel-a64.elf" ]] && a64_kernel_needs_link=1
done
[[ "$ROOT/testkernel/kernel-arm64.ld" -nt "$BUILD/testkernel-a64.elf" ]] && a64_kernel_needs_link=1
if [[ "$a64_kernel_needs_link" == 1 ]]; then
	ld.lld -T "$ROOT/testkernel/kernel-arm64.ld" -nostdlib -static \
		-o "$BUILD/testkernel-a64.elf" "$BUILD/a64-tk-start.o" "$BUILD/a64-tk-kernel.o" "$BUILD/a64-tk-util-arm64.o"
fi

R64_TARGET=riscv64-efi
R64_UEFI_CFLAGS=(
	--target="$R64_TARGET"
	-fno-pic
	-mcmodel=medany
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mno-relax
	-msmall-data-limit=0
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

for src in main elf memmap util-riscv64 dtree acpi cmdline video placement manifest policy keys epoch; do
	clang "${R64_UEFI_CFLAGS[@]}" "${TRUST_CFLAGS[@]}" -c "$ROOT/loader/$src.c" -o "$BUILD/r64-loader-$src.o"
done
for unit in "${CC_UNITS[@]}"; do
	clang --target="$R64_TARGET" -fno-pic -mcmodel=medany -mno-relax -msmall-data-limit=0 \
		"${CC_CFLAGS[@]}" -c "$CC_LIBRARY/src/$unit.c" -o "$BUILD/r64-loader-cc-${unit##*/}.o"
done
clang "${R64_UEFI_CFLAGS[@]}" -c "$ROOT/loader/macho.c" -o "$BUILD/r64-loader-macho.o"
clang --target="$R64_TARGET" -c "$ROOT/loader/handoff-riscv64.S" -o "$BUILD/r64-loader-handoff.o"

r64_needs_link=0
[[ ! -f "$BUILD/BOOTRISCV64.EFI" ]] && r64_needs_link=1
for obj in "$BUILD"/r64-loader-*.o; do
	[[ "$obj" -nt "$BUILD/BOOTRISCV64.EFI" ]] && r64_needs_link=1
done
if [[ "$r64_needs_link" == 1 ]]; then
	ld.lld -T "$ROOT/loader/riscv64/efi-objlst.ld" -nostdlib -static --emit-relocs \
		-e efi_main \
		-o "$BUILD/r64-loader.elf" "$BUILD"/r64-loader-*.o
	"$BUILD/elf2pe" "$BUILD/r64-loader.elf" "$BUILD/BOOTRISCV64.EFI"
fi

R64_KTARGET=riscv64-unknown-elf
R64_K_CFLAGS=(--target="$R64_KTARGET"
	-fno-pic
	-mcmodel=medany
	-ffreestanding
	-fno-builtin
	-fno-stack-protector
	-fno-stack-check
	-mno-relax
	-msmall-data-limit=0
	-O2
	-Wall
	-Wextra
	-Werror
	-I"$ROOT/include"
	-I"$ROOT/loader"
)

clang "${R64_K_CFLAGS[@]}" -c "$ROOT/testkernel/kernel.c" -o "$BUILD/r64-tk-kernel.o"
clang "${R64_K_CFLAGS[@]}" -c "$ROOT/loader/util-riscv64.c" -o "$BUILD/r64-tk-util-riscv64.o"
clang --target="$R64_KTARGET" -c "$ROOT/testkernel/start-riscv64.S" -o "$BUILD/r64-tk-start.o"

r64_kernel_needs_link=0
[[ ! -f "$BUILD/testkernel-riscv64.elf" ]] && r64_kernel_needs_link=1
for obj in "$BUILD"/r64-tk-*.o; do
	[[ "$obj" -nt "$BUILD/testkernel-riscv64.elf" ]] && r64_kernel_needs_link=1
done
[[ "$ROOT/testkernel/kernel-riscv64.ld" -nt "$BUILD/testkernel-riscv64.elf" ]] && r64_kernel_needs_link=1
if [[ "$r64_kernel_needs_link" == 1 ]]; then
	ld.lld -T "$ROOT/testkernel/kernel-riscv64.ld" -nostdlib -static \
		-o "$BUILD/testkernel-riscv64.elf" "$BUILD/r64-tk-start.o" "$BUILD/r64-tk-kernel.o" "$BUILD/r64-tk-util-riscv64.o"
fi

printf 'build=%s\nmkfat=%s\nloader=%s\ntestkernel=%s\ntestkernel-macho=%s\ntestkext-macho=%s\ntestkernel-macho-a64=%s\ntestkext-macho-a64=%s\nloader-aarch64=%s\ntestkernel-aarch64=%s\nloader-riscv64=%s\ntestkernel-riscv64=%s\n' \
	"$BUILD" "$BUILD/mkfat" "$BUILD/BOOTX64.EFI" "$BUILD/testkernel.elf" "$BUILD/testkernel-macho" \
	"$BUILD/testkext-macho" "$BUILD/testkernel-macho-a64" "$BUILD/testkext-macho-a64" \
	"$BUILD/BOOTAA64.EFI" "$BUILD/testkernel-a64.elf" \
	"$BUILD/BOOTRISCV64.EFI" "$BUILD/testkernel-riscv64.elf"
