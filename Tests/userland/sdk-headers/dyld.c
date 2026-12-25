// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// dyld's headers and the cctools SDK headers they reach (staged from xnu's
// EXTERNAL_HEADERS, ADR-98): <mach-o/dyld.h> needs <mach-o/loader.h>, and
// utils.h the same; nlist.h and fat.h are the other mach-o headers the SDK
// installs; byte_order.h is the <architecture/> header they sit next to.
// dyld.h is the patched tree's (ADR-99): its DYLD_EXCLAVEKIT_UNAVAILABLE
// declarations compile. The sizes and magics are Mach-O's, from Mach-O file
// format, not from this build.

#include <architecture/byte_order.h>
#include <mach-o/dyld.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach-o/utils.h>

_Static_assert(sizeof(struct mach_header) == 28 && sizeof(struct mach_header_64) == 32,
               "mach_header");
_Static_assert(sizeof(struct segment_command) == 56 && sizeof(struct segment_command_64) == 72,
               "segment_command");
_Static_assert(sizeof(struct nlist) == 12 && sizeof(struct nlist_64) == 16, "nlist");
_Static_assert(sizeof(struct fat_header) == 8 && sizeof(struct fat_arch) == 20, "fat");
_Static_assert(MH_MAGIC == 0xfeedface && MH_MAGIC_64 == 0xfeedfacf, "mach magic");
_Static_assert(FAT_MAGIC == 0xcafebabe, "fat magic");
_Static_assert(LC_SEGMENT_64 == 0x19, "load command");

int main(void)
{
    struct mach_header_64 header = {.magic = MH_MAGIC_64, .filetype = MH_EXECUTE};
    struct nlist_64 symbol = {.n_type = N_SECT};
    struct fat_arch slice = {.cputype = CPU_TYPE_X86_64, .align = 12};
    uint32_t swapped = OSSwapInt32(header.magic);

    return (int)(swapped - header.magic) + (int)symbol.n_type + (int)slice.align +
           _dyld_image_count();
}
