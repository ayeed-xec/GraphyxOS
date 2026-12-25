<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The availability table after macOS 14.3

Apple's `availability.dsl` (AvailabilityVersions-157.2, the newest tag published as
of 2026-12-17, and the one the macOS 26.5 release names) ends with the set
`2023_SU_D`: macOS 14.3, iOS 17.3, tvOS 17.3, watchOS 10.3, bridgeOS 8.3, DriverKit
23.3. The headers generated from it therefore define no macro and no version set
for a release after that, and give visionOS no `xros` name. The pinned trees use
all three. This note says what `Manifests/AvailabilityVersions/patches` adds, where
each part comes from, and which part is ours.

## Sources

- **S1** dyld-1378, `mach_o/Platform.cpp` and `Platform.h`: the release epochs
  `fall2023` … `fall2026`, the rule that a spring release is the `.4` of a version
  (`.3` for macOS 13 and earlier), and the comment that macOS, iOS, watchOS and tvOS
  became 26.0 in fall 2025.
- **S2** xnu-12377.121.6, `osfmk/arm64/machine_task.c`,
  `platform_and_sdk_fall_2024_os_or_later`: fall 2024 is macOS 15.0, iOS and tvOS
  18.0, watchOS 11.0, visionOS 2.0.
- **S3** xnu-12377.121.6, `bsd/kern/kern_sysctl.c`, `proc_2025_fall_os_sdk_or_later`,
  "equivalent to `dyld_program_sdk_at_least(dyld_fall_2025_os_versions)`": fall
  2025 is macOS 16.0 or later (released as 26.0) and visionOS 3.0 or later (released
  as 26.0).
- **S4** dyld-1378, `dyld/DyldAPIs.cpp`, `mapFromVersionSet`: a set is looked up in
  the generated `VersionMap.h` as the first entry whose set number is at least the
  one asked for. Set numbers are compared, never decoded.
- **S5** Apple's public release history (its release notes and security-content
  pages): the version numbers each platform shipped and which shipped together.
- **S6** AvailabilityVersions-157.2, `availability.dsl` and `availability` (the
  script): the `availability_aliases=` option of a `platform` line, which makes the
  generated headers accept a second name for the platform.

## What is added

1. **The name `xros` for visionOS** (S6). The `platform visionos` line gains
   `availability_aliases=xros`, so `API_AVAILABLE(xros(26.4))`, which xnu's
   `mach/exclaves.h` uses, expands like `visionos(26.4)`. Nothing is invented.
2. **The versions released after the table ends** (S5), in release order:
   - macOS 14.4–14.7, 15.0–15.7, 26.0–26.5;
   - iOS 17.4–17.7, 18.0–18.7, 26.0–26.5;
   - tvOS 17.4–17.6, 18.0–18.6, 26.0–26.5;
   - watchOS 10.4–10.6, 11.0–11.6, 26.0–26.5;
   - visionOS 1.1–1.3, 2.0–2.6, 26.0–26.5;
   - DriverKit 23.4–23.6, 24.0–24.6, 25.0–25.5.
   An update that shipped the same day as a major release (macOS 14.7 and iOS 17.7
   with 15.0 and 18.0, macOS 15.7 and iOS 18.7 with 26.0) is listed before it, because a set takes the last version
   listed for each platform.
3. **One set per release** (S1–S3 for which versions go together, S5 for the rest).
   The set names follow Apple's naming in the table: `2023_SU_E` … `2023_SU_G`,
   `fall_2024`, `2024_SU_B` … `2024_SU_G`, `fall_2025`, `2025_SU_B` … `2025_SU_F`.
   The Darwin column is the kernel version of that macOS release (23.4.0 … 25.5.0).

## What is ours

- **Set numbers.** Apple's numbers after `2023.14.1` are not published. They follow
  the last pattern the table shows: a fall release is `<year>.9.1` and each update
  after it adds one to the middle field, starting at 12 (`2023.15.1` for spring 2024,
  `2024.9.1` for fall 2024, `2024.12.1` for its first update, `2025.9.1` for fall
  2025). By S4 a number only has to be larger than the one before it, and dyld,
  libSystem and the generated `VersionMap.h` all come from this table, so they agree.
  A binary built against Apple's SDK that passes Apple's own set constant to a dyld
  call would compare against these numbers instead; such calls are Apple's private
  interface.
- **The names from before the renumbering** (`__MAC_16_0`, `__IPHONE_19_0`, which
  S3's comment implies an SDK may carry) are not added: no pinned tree uses them.
- **bridgeOS** is not extended: its versions after 8.3 are not in S1–S5, so every new
  set keeps bridgeOS 8.3.

## Checks

- The generated `AvailabilityVersions.h` defines `__MAC_26_4` as 260400 and
  `__IPHONE_26_4` as 260400, which Libc's `_regex.h` compares against.
- `for_dyld_priv.inc` defines `dyld_fall_2024_os_versions` and
  `dyld_fall_2025_os_versions`, which libSystem's `init.c` uses.
- In `VersionMap.h` the set numbers increase strictly, and the fall 2024 and fall
  2025 entries carry the versions S2 and S3 give.
- A file using `API_AVAILABLE(xros(26.4))` compiles with `-Werror`.

## Open points

- The set numbers, and the visionOS, watchOS and DriverKit point releases, are not
  checked against Apple's own table, which is not published (GAP-71 is the related
  question of checking against an SDK).
- Releases after macOS 26.5 need a new patch when the tree moves past it.
