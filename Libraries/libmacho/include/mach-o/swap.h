/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room declarations of the Mach-O byte-order swaps libmacho exports
 * (Docs/spec/libmacho.md, ADR-148). The function set is taken from Apple's
 * open-source cctools include/mach-o/swap.h.
 */
#ifndef MACH_O_SWAP_H
#define MACH_O_SWAP_H

#include <mach-o/arch.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach-o/reloc.h>
#include <stdint.h>

void swap_fat_header(struct fat_header *fat_header, enum NXByteOrder target_byte_order);
void swap_fat_arch(struct fat_arch *fat_archs, uint32_t nfat_arch,
                   enum NXByteOrder target_byte_order);
void swap_fat_arch_64(struct fat_arch_64 *fat_archs64, uint32_t nfat_arch,
                      enum NXByteOrder target_byte_order);
void swap_mach_header(struct mach_header *mh, enum NXByteOrder target_byte_order);
void swap_mach_header_64(struct mach_header_64 *mh, enum NXByteOrder target_byte_order);
void swap_load_command(struct load_command *lc, enum NXByteOrder target_byte_order);
void swap_segment_command(struct segment_command *sg, enum NXByteOrder target_byte_order);
void swap_segment_command_64(struct segment_command_64 *sg, enum NXByteOrder target_byte_order);
void swap_section(struct section *s, uint32_t nsects, enum NXByteOrder target_byte_order);
void swap_section_64(struct section_64 *s, uint32_t nsects, enum NXByteOrder target_byte_order);
void swap_symtab_command(struct symtab_command *st, enum NXByteOrder target_byte_order);
void swap_dysymtab_command(struct dysymtab_command *dyst, enum NXByteOrder target_byte_order);
void swap_symseg_command(struct symseg_command *ss, enum NXByteOrder target_byte_order);
void swap_fvmlib_command(struct fvmlib_command *fl, enum NXByteOrder target_byte_order);
void swap_dylib_command(struct dylib_command *dl, enum NXByteOrder target_byte_order);
void swap_sub_framework_command(struct sub_framework_command *sub,
                                enum NXByteOrder target_byte_order);
void swap_sub_umbrella_command(struct sub_umbrella_command *usub,
                               enum NXByteOrder target_byte_order);
void swap_sub_library_command(struct sub_library_command *lsub, enum NXByteOrder target_byte_order);
void swap_sub_client_command(struct sub_client_command *csub, enum NXByteOrder target_byte_order);
void swap_prebound_dylib_command(struct prebound_dylib_command *pbdylib,
                                 enum NXByteOrder target_byte_order);
void swap_dylinker_command(struct dylinker_command *dl, enum NXByteOrder target_byte_order);
void swap_fvmfile_command(struct fvmfile_command *ff, enum NXByteOrder target_byte_order);
void swap_thread_command(struct thread_command *t, enum NXByteOrder target_byte_order);
void swap_routines_command(struct routines_command *r, enum NXByteOrder target_byte_order);
void swap_routines_command_64(struct routines_command_64 *r, enum NXByteOrder target_byte_order);
void swap_rpath_command(struct rpath_command *rpc, enum NXByteOrder target_byte_order);
void swap_linkedit_data_command(struct linkedit_data_command *ld,
                                enum NXByteOrder target_byte_order);
void swap_entry_point_command(struct entry_point_command *ep, enum NXByteOrder target_byte_order);
void swap_source_version_command(struct source_version_command *sv,
                                 enum NXByteOrder target_byte_order);
void swap_linker_option_command(struct linker_option_command *lo,
                                enum NXByteOrder target_byte_order);
void swap_uuid_command(struct uuid_command *uc, enum NXByteOrder target_byte_order);
void swap_version_min_command(struct version_min_command *vc, enum NXByteOrder target_byte_order);
void swap_build_version_command(struct build_version_command *bv,
                                enum NXByteOrder target_byte_order);
void swap_build_tool_version(struct build_tool_version *bt, enum NXByteOrder target_byte_order);
void swap_dyld_info_command(struct dyld_info_command *di, enum NXByteOrder target_byte_order);
void swap_encryption_command(struct encryption_info_command *ec,
                             enum NXByteOrder target_byte_order);
void swap_encryption_command_64(struct encryption_info_command_64 *ec64,
                                enum NXByteOrder target_byte_order);
void swap_fileset_entry_command(struct fileset_entry_command *fse,
                                enum NXByteOrder target_byte_order);
void swap_note_command(struct note_command *nc, enum NXByteOrder target_byte_order);
void swap_twolevel_hints_command(struct twolevel_hints_command *tlh,
                                 enum NXByteOrder target_byte_order);
void swap_prebind_cksum_command(struct prebind_cksum_command *pcc,
                                enum NXByteOrder target_byte_order);
void swap_ident_command(struct ident_command *ic, enum NXByteOrder target_byte_order);
void swap_twolevel_hint(struct twolevel_hint *h, enum NXByteOrder target_byte_order);
void swap_dylib_reference(struct dylib_reference *dr, enum NXByteOrder target_byte_order);
void swap_dylib_module(struct dylib_module *dm, enum NXByteOrder target_byte_order);
void swap_dylib_module_64(struct dylib_module_64 *dm64, enum NXByteOrder target_byte_order);
void swap_dylib_table_of_contents(struct dylib_table_of_contents *toc,
                                  enum NXByteOrder target_byte_order);
void swap_nlist(struct nlist *symbol, enum NXByteOrder target_byte_order);
void swap_nlist_64(struct nlist_64 *symbol, enum NXByteOrder target_byte_order);
void swap_relocation_info(struct relocation_info *reloc, enum NXByteOrder target_byte_order);
void swap_indirect_symbols(uint32_t *indirect_symbols, uint32_t nindirect_symbols,
                           enum NXByteOrder target_byte_order);

#endif
