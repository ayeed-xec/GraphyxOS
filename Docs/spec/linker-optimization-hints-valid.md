<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: `LinkerOptimizationHints::valid()`

`mach_o/LinkerOptimizationHints.cpp` in dyld-1378 declares
`Error LinkerOptimizationHints::valid(std::span<const MappedSegment> segments, uint64_t loadAddress) const`
but leaves its body as `return std::move(lohErr);`, where `lohErr` is never
declared, so the pinned tree does not compile. The patch series in
`Manifests/dyld/patches/linker-optimization-hints` supplies the body.

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/dyld/mach_o/LinkerOptimizationHints.cpp:39-89` (`forEachLOH()`: kind 0 ends the stream as padding; otherwise a kind, a non-zero count and count uleb128 addresses; `malformed` from `read_uleb128` returns `Error("malformed uleb128")`) |
| S2 | `Libraries/dyld/mach_o/LinkerOptimizationHints.cpp:122-126` (the unfinished `valid()` body) |
| S3 | `Libraries/dyld/mach_o/LinkerOptimizationHints.h` (`enum class Kind { unknown = 0 }`; `_buffer` holds the `LC_LINKER_OPTIMIZATION_HINT` payload) |
| S4 | `Libraries/dyld/mach_o/Misc.cpp:44-72` (`read_uleb128()`: sets `malformed` and stops on an empty buffer or a value wider than 64 bits) |

## Behavior

1. `valid()` walks `_buffer` with the same framing as `forEachLOH()` (S1).
2. `Kind::unknown` is the only kind defined (S3), so the `segments` and
   `loadAddress` arguments have no content to cross-check and are unused.
3. A stream that ends where a uleb128 value is missing returns
   `Error("malformed uleb128")` (S1, S4); any other stream returns
   `Error::none()`.

## Note

The upstream patch for this function ships with dyld-1378 and is the only
change to this file; no behaviour of `forEachLOH()` changes.
