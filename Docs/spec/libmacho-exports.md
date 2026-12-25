<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libmacho exports

Expected symbol list for `libmacho.dylib`, clean-room BSD-2-Clause code
written from `Docs/spec/libmacho.md` (ADR-148). Measured with `llvm-nm -gUj`
on the built dylib for each target; both targets export the same **72**
names: the 21 architecture-table and section-lookup functions, and the 51
byte-order `swap_*` helpers.

## Exports

Both targets:

    `_NXCombineCpuSubtypes`, `_NXFindBestFatArch`, `_NXFreeArchInfo`,
    `_NXGetAllArchInfos`, `_NXGetArchInfoFromCpuType`,
    `_NXGetArchInfoFromName`, `_NXGetLocalArchInfo`, `_get_edata`, `_get_end`,
    `_get_etext`, `_getsectbyname`, `_getsectbynamefromheader`,
    `_getsectbynamefromheader_64`, `_getsectbynamefromheaderwithswap`,
    `_getsectbynamefromheaderwithswap_64`, `_getsectdata`,
    `_getsectdatafromheader`, `_getsectdatafromheader_64`, `_getsectiondata`,
    `_getsegbyname`, `_getsegmentdata`,

Both targets:

    `_swap_build_tool_version`, `_swap_build_version_command`,
    `_swap_dyld_info_command`, `_swap_dylib_command`, `_swap_dylib_module`,
    `_swap_dylib_module_64`, `_swap_dylib_reference`,
    `_swap_dylib_table_of_contents`, `_swap_dylinker_command`,
    `_swap_dysymtab_command`, `_swap_encryption_command`,
    `_swap_encryption_command_64`, `_swap_entry_point_command`,
    `_swap_fat_arch`, `_swap_fat_arch_64`, `_swap_fat_header`,
    `_swap_fileset_entry_command`, `_swap_fvmfile_command`,
    `_swap_fvmlib_command`, `_swap_ident_command`, `_swap_indirect_symbols`,
    `_swap_linkedit_data_command`, `_swap_linker_option_command`,
    `_swap_load_command`, `_swap_mach_header`, `_swap_mach_header_64`,
    `_swap_nlist`, `_swap_nlist_64`, `_swap_note_command`,
    `_swap_prebind_cksum_command`, `_swap_prebound_dylib_command`,
    `_swap_relocation_info`, `_swap_routines_command`,
    `_swap_routines_command_64`, `_swap_rpath_command`, `_swap_section`,
    `_swap_section_64`, `_swap_segment_command`, `_swap_segment_command_64`,
    `_swap_source_version_command`, `_swap_sub_client_command`,
    `_swap_sub_framework_command`, `_swap_sub_library_command`,
    `_swap_sub_umbrella_command`, `_swap_symseg_command`,
    `_swap_symtab_command`, `_swap_thread_command`, `_swap_twolevel_hint`,
    `_swap_twolevel_hints_command`, `_swap_uuid_command`,
    `_swap_version_min_command`,

## Gaps

The member table counts 90 exports from the SDK symbol-name comparison. Only
names declared in Apple's open-source cctools headers (`mach-o/arch.h`,
`mach-o/getsect.h`, `mach-o/swap.h`) are recorded here; 18 further names are
not declared there and are not listed (count: 18, to be rerun under ADR-13). `swap_ranlib`/`swap_ranlib_64` and a
64-bit `NXFindBestFatArch_64` are not in those headers and are not built.
`forge check-links` reports no undefined symbols (Libc provides
`_NSGetMachExecuteHeader`).
