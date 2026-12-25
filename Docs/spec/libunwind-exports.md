<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libunwind exports

Expected symbol list for `libunwind.dylib`, built by forge from the pinned
LLVM 21.1.6 libunwind tree `Libraries/libunwind` (ADR-153). The list was
recorded from the built dylib with `llvm-nm -gUj` and is the contract the
component test enforces; Mach-O names carry a leading underscore. The built
dylib has **42** exports on `x86_64-graphyx` and **42** on `arm64-graphyx`
(measured with `llvm-nm -gUj`), the same set on both targets.

## Exports

Both targets: `__Unwind_Backtrace`, `__Unwind_DeleteException`,
  `__Unwind_FindEnclosingFunction`, `__Unwind_Find_FDE`,
  `__Unwind_ForcedUnwind`, `__Unwind_GetCFA`, `__Unwind_GetDataRelBase`,
  `__Unwind_GetGR`, `__Unwind_GetIP`, `__Unwind_GetIPInfo`,
  `__Unwind_GetLanguageSpecificData`, `__Unwind_GetRegionStart`,
  `__Unwind_GetTextRelBase`, `__Unwind_RaiseException`, `__Unwind_Resume`,
  `__Unwind_Resume_or_Rethrow`, `__Unwind_SetGR`, `__Unwind_SetIP`,
  `__ZN9libunwind25findDynamicUnwindSectionsEPvP27unw_dynamic_unwind_sections`,
  `___deregister_frame`, `___register_frame`,
  `___unw_add_dynamic_eh_frame_section`, `___unw_add_dynamic_fde`,
  `___unw_add_find_dynamic_unwind_sections`,
  `___unw_remove_dynamic_eh_frame_section`, `___unw_remove_dynamic_fde`,
  `___unw_remove_find_dynamic_unwind_sections`, `_unw_get_fpreg`,
  `_unw_get_proc_info`, `_unw_get_proc_name`, `_unw_get_reg`,
  `_unw_getcontext`, `_unw_init_local`, `_unw_is_fpreg`,
  `_unw_is_signal_frame`, `_unw_iterate_dwarf_unwind_cache`,
  `_unw_local_addr_space`, `_unw_regname`, `_unw_resume`, `_unw_set_fpreg`,
  `_unw_set_reg`, `_unw_step`

## Gap

Apple's macOS 26.5 `libunwind.tbd` records 43 names. The pinned LLVM 21.1.6
sources, built native-only (`LIBUNWIND_ENABLE_CROSS_UNWINDING` is OFF, the
default in `Libraries/libunwind/CMakeLists.txt`), export 42 of them. The
remaining name is an Apple private extension that the pinned sources do not
provide, so ADR-153 leaves it out.

The link gaps are not exports: see the `libunwind` entries in
`Manifests/known-gaps.toml` (Libc 9, dyld 3, libpthread 3 on each target),
which `forge check-links` reports until Libc and libpthread are built.
