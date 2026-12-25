<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libkeymgr exports

Expected symbol list for `libkeymgr.dylib`, built from GRAPHYX's own `Libraries/libkeymgr`.
It is the contract `Tests/userland/libkeymgr` enforces with `llvm-nm -gUj`; Mach-O names
carry a leading underscore. The list is the part of claim 2 of [keymgr.md](keymgr.md) that is
built so far: **5** exports on `x86_64-graphyx` and **5** on `arm64-graphyx`. It becomes final
when the results of probe `keymgr/api` (request R8) show which names macOS 26 exports on each
architecture.

## Exports

Both targets: `__keymgr_get_and_lock_processwide_ptr`, `__keymgr_get_per_thread_data`,
  `__keymgr_set_and_unlock_processwide_ptr`, `__keymgr_set_per_thread_data`,
  `__keymgr_unlock_processwide_ptr`

## Gap

Four names of claim 2 are not built. Each waits for the check lines that say whether macOS 26
has it and what it does, and none is written as a stub in the meantime:

- `__keymgr_get_and_lock_processwide_ptr_2`: claim 9; `pw-2-value`, `pw-2-key-*`,
  `pw-2-relock`, `pw-2-null-out`.
- `___keymgr_dwarf2_register_sections`: claim 21; `dwarf2-first`, `dwarf2-late`. Until it is
  built, an executable whose start-up code calls it does not load.
- `___keymgr_initializer`: claim 22; `initializer-first`, `initializer-late`.
- `___keymgr_global`: claim 3 and the open point on its size and content.
