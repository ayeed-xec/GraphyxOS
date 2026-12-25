/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libmacho: byte-order swaps for the Mach-O structures (ADR-148).
 * Written from Docs/spec/libmacho.md; Apple's cctools swap.h names the set.
 * Each function swaps its operand's fields unconditionally, as the cctools
 * library does: the caller swaps when file and host byte order differ.
 */
#include <mach-o/swap.h>

static uint16_t bs16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

static uint32_t bs32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0x0000ff00u) | ((v << 8) & 0x00ff0000u) | (v << 24);
}

static uint64_t bs64(uint64_t v)
{
    return ((uint64_t)bs32((uint32_t)v) << 32) | bs32((uint32_t)(v >> 32));
}

static uint32_t swap_word(uint32_t v)
{
    return bs32(v);
}

void swap_fat_header(struct fat_header *fh, enum NXByteOrder bo)
{
    (void)bo;
    fh->magic = bs32(fh->magic);
    fh->nfat_arch = bs32(fh->nfat_arch);
}

void swap_fat_arch(struct fat_arch *fa, uint32_t n, enum NXByteOrder bo)
{
    uint32_t i;
    (void)bo;
    for (i = 0; i < n; i++) {
        fa[i].cputype = (cpu_type_t)bs32((uint32_t)fa[i].cputype);
        fa[i].cpusubtype = (cpu_subtype_t)bs32((uint32_t)fa[i].cpusubtype);
        fa[i].offset = bs32(fa[i].offset);
        fa[i].size = bs32(fa[i].size);
        fa[i].align = bs32(fa[i].align);
    }
}

void swap_fat_arch_64(struct fat_arch_64 *fa, uint32_t n, enum NXByteOrder bo)
{
    uint32_t i;
    (void)bo;
    for (i = 0; i < n; i++) {
        fa[i].cputype = (cpu_type_t)bs32((uint32_t)fa[i].cputype);
        fa[i].cpusubtype = (cpu_subtype_t)bs32((uint32_t)fa[i].cpusubtype);
        fa[i].offset = bs64(fa[i].offset);
        fa[i].size = bs64(fa[i].size);
        fa[i].align = bs32(fa[i].align);
        fa[i].reserved = bs32(fa[i].reserved);
    }
}

void swap_mach_header(struct mach_header *mh, enum NXByteOrder bo)
{
    (void)bo;
    mh->magic = bs32(mh->magic);
    mh->cputype = (cpu_type_t)bs32((uint32_t)mh->cputype);
    mh->cpusubtype = (cpu_subtype_t)bs32((uint32_t)mh->cpusubtype);
    mh->filetype = bs32(mh->filetype);
    mh->ncmds = bs32(mh->ncmds);
    mh->sizeofcmds = bs32(mh->sizeofcmds);
    mh->flags = bs32(mh->flags);
}

void swap_mach_header_64(struct mach_header_64 *mh, enum NXByteOrder bo)
{
    (void)bo;
    mh->magic = bs32(mh->magic);
    mh->cputype = (cpu_type_t)bs32((uint32_t)mh->cputype);
    mh->cpusubtype = (cpu_subtype_t)bs32((uint32_t)mh->cpusubtype);
    mh->filetype = bs32(mh->filetype);
    mh->ncmds = bs32(mh->ncmds);
    mh->sizeofcmds = bs32(mh->sizeofcmds);
    mh->flags = bs32(mh->flags);
    mh->reserved = bs32(mh->reserved);
}

void swap_load_command(struct load_command *lc, enum NXByteOrder bo)
{
    (void)bo;
    lc->cmd = bs32(lc->cmd);
    lc->cmdsize = bs32(lc->cmdsize);
}

void swap_segment_command(struct segment_command *sg, enum NXByteOrder bo)
{
    (void)bo;
    sg->cmd = bs32(sg->cmd);
    sg->cmdsize = bs32(sg->cmdsize);
    sg->vmaddr = bs32(sg->vmaddr);
    sg->vmsize = bs32(sg->vmsize);
    sg->fileoff = bs32(sg->fileoff);
    sg->filesize = bs32(sg->filesize);
    sg->maxprot = (vm_prot_t)bs32((uint32_t)sg->maxprot);
    sg->initprot = (vm_prot_t)bs32((uint32_t)sg->initprot);
    sg->nsects = bs32(sg->nsects);
    sg->flags = bs32(sg->flags);
}

void swap_segment_command_64(struct segment_command_64 *sg, enum NXByteOrder bo)
{
    (void)bo;
    sg->cmd = bs32(sg->cmd);
    sg->cmdsize = bs32(sg->cmdsize);
    sg->vmaddr = bs64(sg->vmaddr);
    sg->vmsize = bs64(sg->vmsize);
    sg->fileoff = bs64(sg->fileoff);
    sg->filesize = bs64(sg->filesize);
    sg->maxprot = (vm_prot_t)bs32((uint32_t)sg->maxprot);
    sg->initprot = (vm_prot_t)bs32((uint32_t)sg->initprot);
    sg->nsects = bs32(sg->nsects);
    sg->flags = bs32(sg->flags);
}

void swap_section(struct section *s, uint32_t n, enum NXByteOrder bo)
{
    uint32_t i;
    (void)bo;
    for (i = 0; i < n; i++) {
        s[i].addr = bs32(s[i].addr);
        s[i].size = bs32(s[i].size);
        s[i].offset = bs32(s[i].offset);
        s[i].align = bs32(s[i].align);
        s[i].reloff = bs32(s[i].reloff);
        s[i].nreloc = bs32(s[i].nreloc);
        s[i].flags = bs32(s[i].flags);
        s[i].reserved1 = bs32(s[i].reserved1);
        s[i].reserved2 = bs32(s[i].reserved2);
    }
}

void swap_section_64(struct section_64 *s, uint32_t n, enum NXByteOrder bo)
{
    uint32_t i;
    (void)bo;
    for (i = 0; i < n; i++) {
        s[i].addr = bs64(s[i].addr);
        s[i].size = bs64(s[i].size);
        s[i].offset = bs32(s[i].offset);
        s[i].align = bs32(s[i].align);
        s[i].reloff = bs32(s[i].reloff);
        s[i].nreloc = bs32(s[i].nreloc);
        s[i].flags = bs32(s[i].flags);
        s[i].reserved1 = bs32(s[i].reserved1);
        s[i].reserved2 = bs32(s[i].reserved2);
        s[i].reserved3 = bs32(s[i].reserved3);
    }
}

void swap_symtab_command(struct symtab_command *st, enum NXByteOrder bo)
{
    (void)bo;
    st->cmd = bs32(st->cmd);
    st->cmdsize = bs32(st->cmdsize);
    st->symoff = bs32(st->symoff);
    st->nsyms = bs32(st->nsyms);
    st->stroff = bs32(st->stroff);
    st->strsize = bs32(st->strsize);
}

void swap_dysymtab_command(struct dysymtab_command *d, enum NXByteOrder bo)
{
    (void)bo;
    d->cmd = bs32(d->cmd);
    d->cmdsize = bs32(d->cmdsize);
    d->ilocalsym = bs32(d->ilocalsym);
    d->nlocalsym = bs32(d->nlocalsym);
    d->iextdefsym = bs32(d->iextdefsym);
    d->nextdefsym = bs32(d->nextdefsym);
    d->iundefsym = bs32(d->iundefsym);
    d->nundefsym = bs32(d->nundefsym);
    d->tocoff = bs32(d->tocoff);
    d->ntoc = bs32(d->ntoc);
    d->modtaboff = bs32(d->modtaboff);
    d->nmodtab = bs32(d->nmodtab);
    d->extrefsymoff = bs32(d->extrefsymoff);
    d->nextrefsyms = bs32(d->nextrefsyms);
    d->indirectsymoff = bs32(d->indirectsymoff);
    d->nindirectsyms = bs32(d->nindirectsyms);
    d->extreloff = bs32(d->extreloff);
    d->nextrel = bs32(d->nextrel);
    d->locreloff = bs32(d->locreloff);
    d->nlocrel = bs32(d->nlocrel);
}

void swap_symseg_command(struct symseg_command *ss, enum NXByteOrder bo)
{
    (void)bo;
    ss->cmd = bs32(ss->cmd);
    ss->cmdsize = bs32(ss->cmdsize);
    ss->offset = bs32(ss->offset);
    ss->size = bs32(ss->size);
}

void swap_fvmlib_command(struct fvmlib_command *fl, enum NXByteOrder bo)
{
    (void)bo;
    fl->cmd = bs32(fl->cmd);
    fl->cmdsize = bs32(fl->cmdsize);
    fl->fvmlib.name.offset = bs32(fl->fvmlib.name.offset);
    fl->fvmlib.minor_version = bs32(fl->fvmlib.minor_version);
    fl->fvmlib.header_addr = bs32(fl->fvmlib.header_addr);
}

void swap_dylib_command(struct dylib_command *dl, enum NXByteOrder bo)
{
    (void)bo;
    dl->cmd = bs32(dl->cmd);
    dl->cmdsize = bs32(dl->cmdsize);
    dl->dylib.name.offset = bs32(dl->dylib.name.offset);
    dl->dylib.timestamp = bs32(dl->dylib.timestamp);
    dl->dylib.current_version = bs32(dl->dylib.current_version);
    dl->dylib.compatibility_version = bs32(dl->dylib.compatibility_version);
}

void swap_sub_framework_command(struct sub_framework_command *sub, enum NXByteOrder bo)
{
    (void)bo;
    sub->cmd = bs32(sub->cmd);
    sub->cmdsize = bs32(sub->cmdsize);
    sub->umbrella.offset = bs32(sub->umbrella.offset);
}

void swap_sub_umbrella_command(struct sub_umbrella_command *usub, enum NXByteOrder bo)
{
    (void)bo;
    usub->cmd = bs32(usub->cmd);
    usub->cmdsize = bs32(usub->cmdsize);
    usub->sub_umbrella.offset = bs32(usub->sub_umbrella.offset);
}

void swap_sub_library_command(struct sub_library_command *lsub, enum NXByteOrder bo)
{
    (void)bo;
    lsub->cmd = bs32(lsub->cmd);
    lsub->cmdsize = bs32(lsub->cmdsize);
    lsub->sub_library.offset = bs32(lsub->sub_library.offset);
}

void swap_sub_client_command(struct sub_client_command *csub, enum NXByteOrder bo)
{
    (void)bo;
    csub->cmd = bs32(csub->cmd);
    csub->cmdsize = bs32(csub->cmdsize);
    csub->client.offset = bs32(csub->client.offset);
}

void swap_prebound_dylib_command(struct prebound_dylib_command *p, enum NXByteOrder bo)
{
    (void)bo;
    p->cmd = bs32(p->cmd);
    p->cmdsize = bs32(p->cmdsize);
    p->name.offset = bs32(p->name.offset);
    p->nmodules = bs32(p->nmodules);
    p->linked_modules.offset = bs32(p->linked_modules.offset);
}

void swap_dylinker_command(struct dylinker_command *dl, enum NXByteOrder bo)
{
    (void)bo;
    dl->cmd = bs32(dl->cmd);
    dl->cmdsize = bs32(dl->cmdsize);
    dl->name.offset = bs32(dl->name.offset);
}

void swap_fvmfile_command(struct fvmfile_command *ff, enum NXByteOrder bo)
{
    (void)bo;
    ff->cmd = bs32(ff->cmd);
    ff->cmdsize = bs32(ff->cmdsize);
    ff->name.offset = bs32(ff->name.offset);
    ff->header_addr = bs32(ff->header_addr);
}

void swap_thread_command(struct thread_command *t, enum NXByteOrder bo)
{
    (void)bo;
    t->cmd = bs32(t->cmd);
    t->cmdsize = bs32(t->cmdsize);
}

void swap_routines_command(struct routines_command *r, enum NXByteOrder bo)
{
    (void)bo;
    r->cmd = bs32(r->cmd);
    r->cmdsize = bs32(r->cmdsize);
    r->init_address = bs32(r->init_address);
    r->init_module = bs32(r->init_module);
    r->reserved1 = bs32(r->reserved1);
    r->reserved2 = bs32(r->reserved2);
    r->reserved3 = bs32(r->reserved3);
    r->reserved4 = bs32(r->reserved4);
    r->reserved5 = bs32(r->reserved5);
    r->reserved6 = bs32(r->reserved6);
}

void swap_routines_command_64(struct routines_command_64 *r, enum NXByteOrder bo)
{
    (void)bo;
    r->cmd = bs32(r->cmd);
    r->cmdsize = bs32(r->cmdsize);
    r->init_address = bs64(r->init_address);
    r->init_module = bs64(r->init_module);
    r->reserved1 = bs64(r->reserved1);
    r->reserved2 = bs64(r->reserved2);
    r->reserved3 = bs64(r->reserved3);
    r->reserved4 = bs64(r->reserved4);
    r->reserved5 = bs64(r->reserved5);
    r->reserved6 = bs64(r->reserved6);
}

void swap_rpath_command(struct rpath_command *rpc, enum NXByteOrder bo)
{
    (void)bo;
    rpc->cmd = bs32(rpc->cmd);
    rpc->cmdsize = bs32(rpc->cmdsize);
    rpc->path.offset = bs32(rpc->path.offset);
}

void swap_linkedit_data_command(struct linkedit_data_command *ld, enum NXByteOrder bo)
{
    (void)bo;
    ld->cmd = bs32(ld->cmd);
    ld->cmdsize = bs32(ld->cmdsize);
    ld->dataoff = bs32(ld->dataoff);
    ld->datasize = bs32(ld->datasize);
}

void swap_entry_point_command(struct entry_point_command *ep, enum NXByteOrder bo)
{
    (void)bo;
    ep->cmd = bs32(ep->cmd);
    ep->cmdsize = bs32(ep->cmdsize);
    ep->entryoff = bs64(ep->entryoff);
    ep->stacksize = bs64(ep->stacksize);
}

void swap_source_version_command(struct source_version_command *sv, enum NXByteOrder bo)
{
    (void)bo;
    sv->cmd = bs32(sv->cmd);
    sv->cmdsize = bs32(sv->cmdsize);
    sv->version = bs64(sv->version);
}

void swap_linker_option_command(struct linker_option_command *lo, enum NXByteOrder bo)
{
    (void)bo;
    lo->cmd = bs32(lo->cmd);
    lo->cmdsize = bs32(lo->cmdsize);
    lo->count = bs32(lo->count);
}

void swap_uuid_command(struct uuid_command *uc, enum NXByteOrder bo)
{
    (void)bo;
    uc->cmd = bs32(uc->cmd);
    uc->cmdsize = bs32(uc->cmdsize);
}

void swap_version_min_command(struct version_min_command *vc, enum NXByteOrder bo)
{
    (void)bo;
    vc->cmd = bs32(vc->cmd);
    vc->cmdsize = bs32(vc->cmdsize);
    vc->version = bs32(vc->version);
    vc->sdk = bs32(vc->sdk);
}

void swap_build_version_command(struct build_version_command *bv, enum NXByteOrder bo)
{
    (void)bo;
    bv->cmd = bs32(bv->cmd);
    bv->cmdsize = bs32(bv->cmdsize);
    bv->platform = bs32(bv->platform);
    bv->minos = bs32(bv->minos);
    bv->sdk = bs32(bv->sdk);
    bv->ntools = bs32(bv->ntools);
}

void swap_build_tool_version(struct build_tool_version *bt, enum NXByteOrder bo)
{
    (void)bo;
    bt->tool = bs32(bt->tool);
    bt->version = bs32(bt->version);
}

void swap_dyld_info_command(struct dyld_info_command *di, enum NXByteOrder bo)
{
    (void)bo;
    di->cmd = bs32(di->cmd);
    di->cmdsize = bs32(di->cmdsize);
    di->rebase_off = bs32(di->rebase_off);
    di->rebase_size = bs32(di->rebase_size);
    di->bind_off = bs32(di->bind_off);
    di->bind_size = bs32(di->bind_size);
    di->weak_bind_off = bs32(di->weak_bind_off);
    di->weak_bind_size = bs32(di->weak_bind_size);
    di->lazy_bind_off = bs32(di->lazy_bind_off);
    di->lazy_bind_size = bs32(di->lazy_bind_size);
    di->export_off = bs32(di->export_off);
    di->export_size = bs32(di->export_size);
}

void swap_encryption_command(struct encryption_info_command *ec, enum NXByteOrder bo)
{
    (void)bo;
    ec->cmd = bs32(ec->cmd);
    ec->cmdsize = bs32(ec->cmdsize);
    ec->cryptoff = bs32(ec->cryptoff);
    ec->cryptsize = bs32(ec->cryptsize);
    ec->cryptid = bs32(ec->cryptid);
}

void swap_encryption_command_64(struct encryption_info_command_64 *ec, enum NXByteOrder bo)
{
    (void)bo;
    ec->cmd = bs32(ec->cmd);
    ec->cmdsize = bs32(ec->cmdsize);
    ec->cryptoff = bs32(ec->cryptoff);
    ec->cryptsize = bs32(ec->cryptsize);
    ec->cryptid = bs32(ec->cryptid);
    ec->pad = bs32(ec->pad);
}

void swap_fileset_entry_command(struct fileset_entry_command *fse, enum NXByteOrder bo)
{
    (void)bo;
    fse->cmd = bs32(fse->cmd);
    fse->cmdsize = bs32(fse->cmdsize);
    fse->vmaddr = bs64(fse->vmaddr);
    fse->fileoff = bs64(fse->fileoff);
    fse->entry_id.offset = bs32(fse->entry_id.offset);
    fse->reserved = bs32(fse->reserved);
}

void swap_note_command(struct note_command *nc, enum NXByteOrder bo)
{
    (void)bo;
    nc->cmd = bs32(nc->cmd);
    nc->cmdsize = bs32(nc->cmdsize);
    nc->offset = bs64(nc->offset);
    nc->size = bs64(nc->size);
}

void swap_twolevel_hints_command(struct twolevel_hints_command *t, enum NXByteOrder bo)
{
    (void)bo;
    t->cmd = bs32(t->cmd);
    t->cmdsize = bs32(t->cmdsize);
    t->offset = bs32(t->offset);
    t->nhints = bs32(t->nhints);
}

void swap_prebind_cksum_command(struct prebind_cksum_command *p, enum NXByteOrder bo)
{
    (void)bo;
    p->cmd = bs32(p->cmd);
    p->cmdsize = bs32(p->cmdsize);
    p->cksum = bs32(p->cksum);
}

void swap_ident_command(struct ident_command *ic, enum NXByteOrder bo)
{
    (void)bo;
    ic->cmd = bs32(ic->cmd);
    ic->cmdsize = bs32(ic->cmdsize);
}

void swap_twolevel_hint(struct twolevel_hint *h, enum NXByteOrder bo)
{
    uint32_t w;
    (void)bo;
    __builtin_memcpy(&w, h, sizeof(w));
    w = swap_word(w);
    __builtin_memcpy(h, &w, sizeof(w));
}

void swap_dylib_reference(struct dylib_reference *dr, enum NXByteOrder bo)
{
    uint32_t w;
    (void)bo;
    __builtin_memcpy(&w, dr, sizeof(w));
    w = swap_word(w);
    __builtin_memcpy(dr, &w, sizeof(w));
}

void swap_dylib_module(struct dylib_module *dm, enum NXByteOrder bo)
{
    (void)bo;
    dm->module_name = bs32(dm->module_name);
    dm->iextdefsym = bs32(dm->iextdefsym);
    dm->nextdefsym = bs32(dm->nextdefsym);
    dm->irefsym = bs32(dm->irefsym);
    dm->nrefsym = bs32(dm->nrefsym);
    dm->ilocalsym = bs32(dm->ilocalsym);
    dm->nlocalsym = bs32(dm->nlocalsym);
    dm->iextrel = bs32(dm->iextrel);
    dm->nextrel = bs32(dm->nextrel);
    dm->iinit_iterm = bs32(dm->iinit_iterm);
    dm->ninit_nterm = bs32(dm->ninit_nterm);
    dm->objc_module_info_addr = bs32(dm->objc_module_info_addr);
    dm->objc_module_info_size = bs32(dm->objc_module_info_size);
}

void swap_dylib_module_64(struct dylib_module_64 *dm, enum NXByteOrder bo)
{
    (void)bo;
    dm->module_name = bs32(dm->module_name);
    dm->iextdefsym = bs32(dm->iextdefsym);
    dm->nextdefsym = bs32(dm->nextdefsym);
    dm->irefsym = bs32(dm->irefsym);
    dm->nrefsym = bs32(dm->nrefsym);
    dm->ilocalsym = bs32(dm->ilocalsym);
    dm->nlocalsym = bs32(dm->nlocalsym);
    dm->iextrel = bs32(dm->iextrel);
    dm->nextrel = bs32(dm->nextrel);
    dm->iinit_iterm = bs32(dm->iinit_iterm);
    dm->ninit_nterm = bs32(dm->ninit_nterm);
    dm->objc_module_info_size = bs32(dm->objc_module_info_size);
    dm->objc_module_info_addr = bs64(dm->objc_module_info_addr);
}

void swap_dylib_table_of_contents(struct dylib_table_of_contents *toc, enum NXByteOrder bo)
{
    (void)bo;
    toc->symbol_index = bs32(toc->symbol_index);
    toc->module_index = bs32(toc->module_index);
}

void swap_nlist(struct nlist *symbol, enum NXByteOrder bo)
{
    (void)bo;
    symbol->n_un.n_strx = bs32(symbol->n_un.n_strx);
    symbol->n_desc = (int16_t)bs16((uint16_t)symbol->n_desc);
    symbol->n_value = bs32(symbol->n_value);
}

void swap_nlist_64(struct nlist_64 *symbol, enum NXByteOrder bo)
{
    (void)bo;
    symbol->n_un.n_strx = bs32(symbol->n_un.n_strx);
    symbol->n_desc = bs16(symbol->n_desc);
    symbol->n_value = bs64(symbol->n_value);
}

void swap_relocation_info(struct relocation_info *reloc, enum NXByteOrder bo)
{
    uint32_t w;
    (void)bo;
    reloc->r_address = (int32_t)bs32((uint32_t)reloc->r_address);
    __builtin_memcpy(&w, (const char *)reloc + sizeof(uint32_t), sizeof(w));
    w = swap_word(w);
    __builtin_memcpy((char *)reloc + sizeof(uint32_t), &w, sizeof(w));
}

void swap_indirect_symbols(uint32_t *indirect_symbols, uint32_t nindirect_symbols,
                           enum NXByteOrder bo)
{
    uint32_t i;
    (void)bo;
    for (i = 0; i < nindirect_symbols; i++)
        indirect_symbols[i] = bs32(indirect_symbols[i]);
}
