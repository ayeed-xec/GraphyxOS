<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Mach-O: universal (fat) file header

The big-endian archive that wraps several Mach-O slices, as read and written
by dyld's `mach_o/Universal.cpp`, `common/MachOFile.cpp` and
`mach_o_writer/UniversalWriter.cpp`. xnu's `EXTERNAL_HEADERS/mach-o/fat.h`
only describes the 32-bit entry (`fat_arch`), which cannot address the slice
offsets dyld's writer emits once a slice starts past 4 GiB, so GRAPHYX stages
its own `<mach-o/fat.h>` (BSD-2-Clause) with the 64-bit entry beside it.

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/dyld/common/MachOFile.cpp` (reads `FAT_MAGIC` and `FAT_MAGIC_64` headers, bounds-checks `nfat_arch` against `sizeof(fat_arch_64)`) |
| S2 | `Libraries/dyld/mach_o/Universal.cpp` (validates `fh.magic` against `FAT_MAGIC` and `FAT_MAGIC_64`, sizes the header from `sizeof(fat_header)` and `sizeof(fat_arch_64)`) |
| S3 | `Libraries/dyld/mach_o_writer/UniversalWriter.cpp` (writes a fat64 file when the largest slice offset exceeds `0x100000000`, sets `magic` to `FAT_MAGIC_64`, big-endian `nfat_arch`, and each `fat_arch_64` entry) |
| S4 | `Libraries/dyld/mach_o/Architecture.cpp` (`Architecture(const fat_arch_64*)` and `set(fat_arch_64&)` read and write `cputype` and `cpusubtype` big-endian) |
| S5 | `Kernel/xnu/EXTERNAL_HEADERS/mach-o/fat.h` (the 32-bit header: `fat_header`, `fat_arch`, `FAT_MAGIC`, `FAT_CIGAM`) |

## Behavior

1. All fields are stored big-endian; readers convert with `OSSwapBigToHost*`
   and writers with `OSSwapHostToBig*` (S1, S3, S4).
2. A file starts with `fat_header.magic` equal to `FAT_MAGIC` (32-bit entries)
   or `FAT_MAGIC_64` (64-bit entries) (S1, S2, S3).
3. `FAT_MAGIC` is `0xcafebabe`, `FAT_CIGAM` is `0xbebafeca`; `FAT_MAGIC_64` is
   `0xcafebabf`, `FAT_CIGAM_64` is `0xbfbafeca` (byte-swapped forms) (S5 for
   the 32-bit pair; the 64-bit pair is the published fat64 magic used by
   LLVM's `BinaryFormat/MachO.h` and Apple's open-source cctools header).
4. `fat_arch_64` has the same leading `cputype` and `cpusubtype` as `fat_arch`,
   then a 64-bit `offset` and 64-bit `size`, then the 32-bit `align` (a power
   of two) and a 32-bit `reserved` word written as zero (S3: `offset` and
   `size` through `OSSwapHostToBigInt64`, `align` through
   `OSSwapHostToBigInt32`, `reserved = 0`; `sizeof(fat_arch_64)` is used by
   the readers in S1 and S2 as the stride of the entry array).

## State and formats

```c
struct fat_header {
    uint32_t magic;      /* FAT_MAGIC or FAT_MAGIC_64 */
    uint32_t nfat_arch;  /* number of fat_arch or fat_arch_64 entries */
};

struct fat_arch {
    cpu_type_t    cputype;     /* 4 bytes */
    cpu_subtype_t cpusubtype;  /* 4 bytes */
    uint32_t      offset;      /* file offset of the slice */
    uint32_t      size;        /* size of the slice */
    uint32_t      align;       /* alignment as a power of 2 */
};

struct fat_arch_64 {
    cpu_type_t    cputype;     /* 4 bytes */
    cpu_subtype_t cpusubtype;  /* 4 bytes */
    uint64_t      offset;      /* 8 bytes, big-endian on disk */
    uint64_t      size;        /* 8 bytes, big-endian on disk */
    uint32_t      align;       /* 4 bytes, power of 2 */
    uint32_t      reserved;    /* 4 bytes, zero */
};
```

Sizes: `fat_header` 8, `fat_arch` 20, `fat_arch_64` 32 bytes. The first
slice starts at the first aligned offset at or after the header and all
entries (S3).

## Tests

- The host libmach_o test (Phase 5) builds a two-slice fat64 file through
  dyld's `Universal` and `Architecture` code and asserts the header magic
  (`0xcafebabf` big-endian), entry stride `sizeof(fat_arch_64) == 32`, and the
  round-tripped slice offsets and architectures; it also rejects a file with
  `nfat_arch` larger than the header space allows, as `MachOFile.cpp` does.

## Open points

- `FAT_CIGAM_64` is defined for completeness; no code in the pinned dyld tree
  reads it.
