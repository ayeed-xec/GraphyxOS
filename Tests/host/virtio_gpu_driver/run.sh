#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
#
# The IOKit half of the virtio-gpu driver (ADR-614 to ADR-616) on the host, with
# iokit.h in place of the kernel and Tests/host/virtio_gpu's model as the device:
# clang and gcc-14 with -Werror, address and undefined sanitizers.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
kexts="$(cd "$here/../../.." && pwd)/Kernel/Extensions"
driver="$kexts/VirtIOGPU/src"
model="$here/../virtio_gpu"
graphics="$kexts/IOGraphicsFamily/IOGraphicsFamily/IOKit/graphics"
out="${BUILD_DIR:-$(mktemp -d)}"
mkdir -p "$out/include/IOKit/graphics" "$out/include/IOKit/pci" "$out/include/kern" "$out/include/sys"

# The kernel's headers by name. The numbers of the graphics family are its own.
for name in IOKit/{IOTypes,IOKitKeys,IOKitKeysPrivate,IOBufferMemoryDescriptor,IOCommandGate}.h \
	IOKit/{IOInterruptEventSource,IOTimerEventSource,IOUserClient,IODeviceTreeSupport}.h \
	IOKit/{IOLib,IOPlatformExpert,IOSubMemoryDescriptor}.h IOKit/pci/IOPCIDevice.h \
	IOKit/graphics/IOFramebuffer.h kern/clock.h sys/sysctl.h; do
	[[ -e "$out/include/$name" ]] || echo '#include "iokit.h"' >"$out/include/$name"
done
for name in "$graphics"/{IOGraphicsTypes,IOGraphicsTypesPrivate}.h \
	"$kexts"/IOGraphicsFamily-support/include/{IOFramebufferModes,IOFramebufferSwap}.h; do
	[[ -e "$out/include/IOKit/graphics/${name##*/}" ]] || ln -s "$name" "$out/include/IOKit/graphics/"
done

sizes=(-DMODEL_MEMORY="(16 << 20)" -DMODEL_SCREEN="(640 * 480)")
common=(-g -O1 -Wall -Wextra -Werror -Wshadow "-fsanitize=address,undefined"
	-fno-sanitize-recover=all "${sizes[@]}" -I "$driver" -I "$model" -I "$here")
for compiler in clang gcc-14; do
	case $compiler in
	clang) cxx=(clang++ -Wno-c99-designator) ;;
	# An object is zeroed before its constructor, as in the kernel.
	*) cxx=(g++-14 -fno-lifetime-dse) ;;
	esac
	if ! command -v "$compiler" >/dev/null 2>&1 || ! command -v "${cxx[0]}" >/dev/null 2>&1; then
		echo "virtio_gpu_driver: $compiler not installed; skipped"
		continue
	fi
	objects=()
	for source in "$driver/virtio_gpu.c" "$model/model.c"; do
		objects+=("$out/$compiler-$(basename "$source").o")
		"$compiler" -std=gnu11 "${common[@]}" -c -o "${objects[-1]}" "$source"
	done
	# The driver asks the core for its registers and gives it its own way to them:
	# here both go to the model.
	for source in "$driver"/{VirtIOGPUFramebuffer,VirtIOGPUSwapClient,PixelMemory}.cpp \
		"$here/check.cpp"; do
		names=(-Dvirtio_gpu_layout=model_find_registers -Dvirtio_gpu_init=model_take_core)
		[[ $source != */check.cpp ]] || names=()
		objects+=("$out/$compiler-$(basename "$source").o")
		"${cxx[@]}" -std=gnu++17 -Wno-unused-parameter \
			"${common[@]}" "${names[@]}" -isystem "$out/include" -c -o "${objects[-1]}" "$source"
	done
	"${cxx[0]}" -fsanitize=address,undefined -o "$out/check-$compiler" "${objects[@]}"
	"$out/check-$compiler"
done
