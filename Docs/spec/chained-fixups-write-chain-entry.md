<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# mach-o: PointerFormat::writeChainEntry base method

The default body of the virtual method the chained-fixups writer uses to
write one fixup chain entry, declared for every pointer format but omitted
from Apple's dyld-1378 `ChainedFixups.cpp` when no format overrides it.

## Sources

| ID | Source | What it gives |
| --- | --- | --- |
| D1 | `Libraries/dyld/mach_o/ChainedFixups.h:81` | the non-pure virtual declaration of `writeChainEntry` on `PointerFormat` |
| D2 | `Libraries/dyld/mach_o/ChainedFixups.cpp:485, 725, 818` | derived formats that override it and return an `Error` for entries they cannot encode |
| D3 | `Libraries/dyld/mach_o_writer/ChainedFixupsWriter.cpp:495, 520, 529, 555` | the call sites: write the entry, stop and report the returned `Error` if it is not empty |

D1 makes the method virtual with a body, not pure, so every format inherits
it; dyld-1378 ships no definition of that body, which leaves a link error
for any program that includes `ChainedFixups.cpp` (libmach_o, libdyld, dyld).

## Behavior

`PointerFormat::writeChainEntry(fixup, nextLoc, preferedLoadAddress,
mappedSegments)` on a format that does not override it returns an `Error`
naming the format: `"pointer format '<name>' does not support writing chained
fixups"`. The arguments are not examined. The writer propagates that error
(D3), so an unsupported format fails loudly instead of writing a wrong chain
entry.

## State and formats

Added by `Manifests/dyld/patches/write-chain-entry/0001-define-base-writeChainEntry.patch`.

```cpp
Error ChainedFixups::PointerFormat::writeChainEntry(const Fixup&, const void*, uint64_t, std::span<const MappedSegment*>) const
{
    return Error("pointer format '%s' does not support writing chained fixups", name());
}
```

## Tests

- libmach_o links without an undefined `PointerFormat::writeChainEntry`.
- Formats that override the method keep their own behaviour (D2).

## Open points

- If Apple publishes a definition in a later dyld tag, take theirs and drop
  the patch.
