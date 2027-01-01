// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The arm64 boot collection (design-kernel-collection.md 2.7, 5.4, E5;
//! ADR-172). On arm64 the collection header must sit at the kernel's link
//! address (`arm_slide_rebase_and_sign_image`: `kc_mh = VM_KERNEL_LINK_ADDRESS +
//! slide`), and `arm_vm_init` takes the kexts' text, const data and data from
//! the collection's top-level `__TEXT_EXEC`, `__DATA_CONST` and `__DATA` right
//! after the kernel's `__LAST`, `__LASTDATA_CONST` and (empty) `__PRELINK_DATA`.
//! So the kernel member moves and its segments and the kexts' segments are
//! regrouped by class, every PC-relative reference between segments fixed
//! through the members' `LC_SEGMENT_SPLIT_INFO` (v2) and every pointer moved
//! with its target. Layout, all 16 KiB pages, file offset = VA - link address:
//!
//! ```text
//! __TEXT          collection header, kernel __TEXT
//! __PRELINK_TEXT  kext __TEXT segments (kernel's empty __PRELINK_TEXT at its start)
//! __PRELINK_INFO  the prelink plist
//! __DATA_CONST    kernel __DATA_CONST, __LASTDATA_CONST, kext __DATA_CONST
//! __TEXT_EXEC     kernel __TEXT_EXEC, __KLD, __LAST, kext __TEXT_EXEC
//! __DATA          kernel __KLDDATA, __DATA, __BOOTDATA, empty __PRELINK_DATA, kext __DATA
//! __LINKEDIT      kernel __LINKINFO and __LINKEDIT, each kext's symbols
//! ```
//!
//! The kext regions after the kernel's anchors are at least one page each, so
//! `arm_vm_init`'s "both new segments or neither" rule holds with any set of
//! kexts.

use super::*;
use crate::split::{self, SplitRef};

const PAGE: u64 = ARM64_PAGE_SIZE as u64;
const KERNEL_ID: &str = "com.apple.kernel";
const LC_UNIXTHREAD: u32 = 0x5;
const ARM_THREAD_STATE64: u32 = 6;
const ARM_THREAD_STATE64_COUNT: u32 = 68;
/// `__DATA,...` offset of `pc` in an `LC_UNIXTHREAD` ARM_THREAD_STATE64 command.
const UNIXTHREAD_PC: usize = 16 + 32 * 8;
const KMOD_ADDRESS: u64 = 156;
const KMOD_SIZE: u64 = 164;

const TOP_SEGMENTS: [&str; 7] = [
    "__TEXT",
    "__PRELINK_TEXT",
    "__PRELINK_INFO",
    "__DATA_CONST",
    "__TEXT_EXEC",
    "__DATA",
    "__LINKEDIT",
];

/// The kernel's empty prelink segments: `arm_vm_init` asserts each has an
/// address and no size.
const KERNEL_EMPTY: [&str; 7] = [
    "__PRELINK_TEXT",
    "__PRELINK_INFO",
    "__PLK_TEXT_EXEC",
    "__PRELINK_DATA",
    "__PLK_DATA_CONST",
    "__PLK_LLVM_COV",
    "__PLK_LINKEDIT",
];

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Class {
    Text,
    PrelinkText,
    DataConst,
    TextExec,
    Data,
    Linkedit,
}

fn kernel_class(name: &str) -> Result<Option<Class>, String> {
    Ok(Some(match name {
        "__TEXT" => Class::Text,
        "__DATA_CONST" | "__LASTDATA_CONST" => Class::DataConst,
        "__TEXT_EXEC" | "__KLD" | "__LAST" => Class::TextExec,
        "__KLDDATA" | "__DATA" | "__HIBDATA" | "__BOOTDATA" => Class::Data,
        "__LINKINFO" | "__LINKEDIT" => Class::Linkedit,
        other if KERNEL_EMPTY.contains(&other) => return Ok(None),
        other => {
            return Err(fail(&format!(
                "arm64 kernel segment {other} has no place in the collection layout"
            )))
        }
    }))
}

fn kext_class(id: &str, segment: &Segment) -> Result<Class, String> {
    Ok(match segment.name.as_str() {
        "__TEXT" => Class::PrelinkText,
        "__TEXT_EXEC" => Class::TextExec,
        "__DATA_CONST" => Class::DataConst,
        "__DATA" => Class::Data,
        "__LINKEDIT" => Class::Linkedit,
        other => {
            return Err(fail(&format!(
                "kext {id}: arm64 segment {other} has no place in the collection layout"
            )))
        }
    })
}

/// One member's move: the old image and the new address of each segment.
struct Moved {
    id: String,
    mach: MachFile,
    new_va: Vec<u64>,
    splits: Vec<SplitRef>,
}

impl Moved {
    fn new(id: &str, mach: MachFile) -> Result<Moved, String> {
        let splits = match mach
            .linkedit_data
            .iter()
            .find(|entry| entry.cmd == LC_SEGMENT_SPLIT_INFO)
        {
            Some(entry) if entry.datasize > 0 => {
                let blob = mach.file_slice(entry.dataoff as u64, entry.datasize as u64)?;
                split::parse_v2(blob).map_err(|error| fail(&format!("{id}: {error}")))?
            }
            _ => {
                let what = "its segments cannot be regrouped";
                return Err(fail(&format!(
                    "{id}: arm64 member has no LC_SEGMENT_SPLIT_INFO; {what}"
                )));
            }
        };
        let count = mach.segments.len();
        Ok(Moved {
            id: id.to_string(),
            mach,
            new_va: vec![u64::MAX; count],
            splits,
        })
    }

    fn placed(&self, index: usize) -> bool {
        self.new_va[index] != u64::MAX
    }

    fn delta(&self, index: usize) -> u64 {
        self.new_va[index].wrapping_sub(self.mach.segments[index].vmaddr)
    }

    /// Old and new address of split-info section n (0 = the mach header).
    fn sections(&self) -> Vec<(u64, u64, usize)> {
        let mut out = vec![(self.mach.segments[0].vmaddr, self.new_va[0], 0usize)];
        for (seg_index, segment) in self.mach.segments.iter().enumerate() {
            for section in &segment.sections {
                out.push((
                    section.addr,
                    section.addr.wrapping_add(self.delta(seg_index)),
                    seg_index,
                ));
            }
        }
        out
    }

    /// The segment holding old address `va`; an address one past a segment's
    /// end belongs to that segment when no segment starts there.
    fn segment_of(&self, va: u64) -> Option<usize> {
        let inside = self.mach.segments.iter().position(|segment| {
            segment.vmsize > 0 && va >= segment.vmaddr && va - segment.vmaddr < segment.vmsize
        });
        inside.or_else(|| {
            self.mach
                .segments
                .iter()
                .position(|segment| segment.vmsize > 0 && va == segment.vmaddr + segment.vmsize)
        })
    }

    fn map_va(&self, va: u64) -> Option<u64> {
        self.segment_of(va)
            .filter(|index| self.placed(*index))
            .map(|index| va.wrapping_add(self.delta(index)))
    }

    fn map_symbol(&self, n_sect: u8, n_value: u64) -> Result<u64, String> {
        let section = self.mach.section_ordinal(n_sect as u32).ok_or_else(|| {
            fail(&format!(
                "{}: symbol in section {n_sect}, which does not exist",
                self.id
            ))
        })?;
        let seg = self
            .mach
            .segments
            .iter()
            .position(|segment| segment.name == section.segname)
            .ok_or_else(|| fail(&format!("{}: section without its segment", self.id)))?;
        Ok(n_value.wrapping_add(self.delta(seg)))
    }

    fn copy_into(&self, file: &mut [u8], link: u64) -> Result<(), String> {
        for (index, segment) in self.mach.segments.iter().enumerate() {
            if segment.filesize == 0 || !self.placed(index) || segment.name == "__LINKEDIT" {
                continue;
            }
            let src = self.mach.file_slice(segment.fileoff, segment.filesize)?;
            let dest = self.new_va[index]
                .checked_sub(link)
                .and_then(|off| usize::try_from(off).ok());
            let end = dest.and_then(|dest| dest.checked_add(src.len()));
            let (Some(dest), Some(end)) = (dest, end) else {
                return Err(fail(&format!(
                    "{}: segment {} lies outside the collection",
                    self.id, segment.name
                )));
            };
            if end > file.len() {
                return Err(fail(&format!(
                    "{}: segment {} runs past the collection",
                    self.id, segment.name
                )));
            }
            file[dest..end].copy_from_slice(src);
        }
        Ok(())
    }

    /// Applies the split info to the copied bytes. Pointers are rewritten to
    /// their target's new address; the sites are returned so the local
    /// relocations do not move them twice.
    fn apply_splits(
        &self,
        file: &mut [u8],
        link: u64,
        sites: &mut Vec<u64>,
        log: &mut Vec<String>,
    ) -> Result<BTreeSet<u64>, String> {
        let sections = self.sections();
        let mut pointer_sites = BTreeSet::new();
        let mut counts: BTreeMap<u8, usize> = BTreeMap::new();
        let mut relaxed = 0usize;
        // ld64 records a pointer to an exported symbol twice, here and as an
        // external relocation. Binding that one writes the whole pointer.
        let base = self.mach.segments[0].vmaddr;
        let bound: BTreeSet<u64> = self
            .mach
            .relocations()?
            .iter()
            .filter(|reloc| reloc.external)
            .map(|reloc| base + reloc.address)
            .collect();
        for entry in &self.splits {
            let (Some(from), Some(to)) = (
                sections.get(entry.from_sect as usize),
                sections.get(entry.to_sect as usize),
            ) else {
                return Err(fail(&format!(
                    "{}: split info names section {} or {}, which does not exist",
                    self.id, entry.from_sect, entry.to_sect
                )));
            };
            let from_seg = from.2;
            let from_old = from.0.wrapping_add(entry.from_off);
            let from_new = from.1.wrapping_add(entry.from_off);
            let to_old = to.0.wrapping_add(entry.to_off);
            let to_new = to.1.wrapping_add(entry.to_off);
            let segment = &self.mach.segments[from_seg];
            let width = match entry.kind {
                split::KIND_POINTER_64 | split::KIND_DELTA_64 => 8,
                _ => 4,
            };
            let inside = from_old
                .checked_sub(segment.vmaddr)
                .and_then(|off| off.checked_add(width))
                .is_some_and(|end| end <= segment.filesize);
            let at = from_new
                .checked_sub(link)
                .and_then(|off| usize::try_from(off).ok())
                .filter(|at| {
                    at.checked_add(width as usize)
                        .is_some_and(|end| end <= file.len())
                });
            let (true, Some(at)) = (inside, at) else {
                return Err(fail(&format!(
                    "{}: split info site 0x{from_old:x} is outside the file bytes of {}",
                    self.id, segment.name
                )));
            };
            let adjust = to_new
                .wrapping_sub(to_old)
                .wrapping_sub(from_new.wrapping_sub(from_old)) as i64;
            match entry.kind {
                split::KIND_POINTER_64 if bound.contains(&from_old) => {}
                split::KIND_POINTER_64 => {
                    let value = rd64(file, at);
                    if value != to_old {
                        return Err(fail(&format!(
                            "{}: pointer at 0x{from_old:x} holds 0x{value:x}, not the split info target 0x{to_old:x}",
                            self.id
                        )));
                    }
                    put_u64(file, at, to_new);
                    sites.push(link + at as u64);
                    pointer_sites.insert(from_old);
                }
                split::KIND_DELTA_64 => {
                    let value = rd64(file, at);
                    put_u64(file, at, value.wrapping_add(adjust as u64));
                }
                split::KIND_DELTA_32 => {
                    let value = rd_i32(file, at) as i64 + adjust;
                    let value = i32::try_from(value).map_err(|_| {
                        fail(&format!(
                            "{}: 32-bit delta at 0x{from_old:x} no longer fits",
                            self.id
                        ))
                    })?;
                    put_i32(file, at, value);
                }
                split::KIND_IMAGE_OFF_32 => {
                    let value = to_new.wrapping_sub(sections[0].1);
                    let value = u32::try_from(value).map_err(|_| {
                        fail(&format!(
                            "{}: image offset at 0x{from_old:x} no longer fits",
                            self.id
                        ))
                    })?;
                    put_u32(file, at, value);
                }
                split::KIND_ARM64_ADRP => {
                    let insn = rd32(file, at);
                    if !split::is_adrp(insn) {
                        // Relaxed by ld64 (ADR or NOP): nothing to rewrite,
                        // which is right only if the distance is unchanged.
                        if adjust != 0 {
                            return Err(fail(&format!(
                                "{}: split info ADRP site 0x{from_old:x} holds 0x{insn:08x}, not an ADRP, and the move changes its distance by {adjust}",
                                self.id
                            )));
                        }
                        relaxed += 1;
                    } else {
                        let insn = split::adrp(insn, from_new, to_new)
                            .map_err(|error| fail(&format!("{}: {error}", self.id)))?;
                        put_u32(file, at, insn);
                    }
                }
                split::KIND_ARM64_OFF12 => {
                    if (to_new ^ to_old) & 0xfff != 0 || (from_new ^ from_old) & 0xfff != 0 {
                        return Err(fail(&format!(
                            "{}: a page offset at 0x{from_old:x} would change (moves are whole pages)",
                            self.id
                        )));
                    }
                }
                split::KIND_ARM64_BR26 => {
                    if adjust != 0 {
                        let insn = split::br26(rd32(file, at), from_new, to_new)
                            .map_err(|error| fail(&format!("{}: {error}", self.id)))?;
                        put_u32(file, at, insn);
                    }
                }
                other => {
                    return Err(fail(&format!(
                        "{}: split info kind {other} at 0x{from_old:x} is not an arm64 kernel kind",
                        self.id
                    )))
                }
            }
            *counts.entry(entry.kind).or_insert(0) += 1;
        }
        let summary = counts
            .iter()
            .map(|(kind, count)| format!("kind{kind}={count}"))
            .collect::<Vec<_>>()
            .join(" ");
        log.push(format!("  split {summary} relaxed-adrp={relaxed}"));
        Ok(pointer_sites)
    }

    /// Local relocations (UNSIGNED, 64-bit) whose site the split info did not
    /// already cover: the pointer moves with the segment it points into.
    fn apply_local_relocs(
        &self,
        file: &mut [u8],
        link: u64,
        covered: &BTreeSet<u64>,
        sites: &mut Vec<u64>,
        log: &mut Vec<String>,
    ) -> Result<(), String> {
        let base = self.mach.segments[0].vmaddr;
        let mut moved = 0usize;
        let mut skipped = 0usize;
        for reloc in self.mach.relocations()? {
            if reloc.external {
                continue;
            }
            if reloc.kind != 0 || reloc.length != 3 || reloc.pcrel {
                return Err(fail(&format!(
                    "{}: unsupported local relocation type {} (length {}, pcrel {}) at 0x{:x}",
                    self.id, reloc.kind, reloc.length, reloc.pcrel as u8, reloc.address
                )));
            }
            let site = base + reloc.address;
            if covered.contains(&site) {
                skipped += 1;
                continue;
            }
            let new_site = self.map_va(site).ok_or_else(|| {
                fail(&format!(
                    "{}: local relocation at 0x{site:x} is outside every segment",
                    self.id
                ))
            })?;
            let at = (new_site - link) as usize;
            let value = rd64(file, at);
            let new_value = self.map_va(value).ok_or_else(|| {
                fail(&format!(
                    "{}: pointer at 0x{site:x} holds 0x{value:x}, outside every segment",
                    self.id
                ))
            })?;
            put_u64(file, at, new_value);
            sites.push(new_site);
            moved += 1;
        }
        log.push(format!(
            "  rebase {moved} local relocation(s), {skipped} already moved by split info"
        ));
        Ok(())
    }

    /// The member's load commands for its new place: segment and section
    /// addresses and file offsets, flags; the caller fixes the linkedit.
    fn rewritten_header(&self, link: u64) -> Result<MachFile, String> {
        let mut out = self.mach.clone();
        for (index, segment) in self.mach.segments.iter().enumerate() {
            if !self.placed(index) {
                return Err(fail(&format!(
                    "{}: segment {} was not placed",
                    self.id, segment.name
                )));
            }
            let new_va = self.new_va[index];
            let new_fo = new_va - link;
            for (sec_index, section) in segment.sections.iter().enumerate() {
                out.set_section_addr(
                    index,
                    sec_index,
                    section.addr.wrapping_add(self.delta(index)),
                );
                let offset = if is_zerofill_flags(section.flags) || section.offset == 0 {
                    0
                } else {
                    let within = (section.offset as u64)
                        .checked_sub(segment.fileoff)
                        .ok_or_else(|| {
                            fail(&format!(
                                "{}: section {},{} lies before its segment's file bytes",
                                self.id, section.segname, section.sectname
                            ))
                        })?;
                    u32::try_from(new_fo + within).map_err(|_| {
                        fail(&format!(
                            "{}: section {},{} offset does not fit in 32 bits",
                            self.id, section.segname, section.sectname
                        ))
                    })?
                };
                out.set_section_offset(index, sec_index, offset);
            }
            out.set_segment_vmaddr(index, new_va);
            out.set_segment_fileoff(index, new_fo);
        }
        out.or_flags(MH_DYLIB_IN_CACHE);
        Ok(out)
    }
}

struct Cursor {
    va: u64,
}

impl Cursor {
    fn place(&mut self, size: u64) -> u64 {
        let at = align_up_u64(self.va, PAGE);
        self.va = at + align_up_u64(size, PAGE);
        at
    }
    fn here(&self) -> u64 {
        align_up_u64(self.va, PAGE)
    }
}

struct ArmKext {
    kext: Kext,
    moved: Moved,
    blob: Vec<u8>,
    blob_va: u64,
    str_off: usize,
}

fn find_unixthread(mach: &MachFile) -> Result<usize, String> {
    let mut offset = mach.header_offset + 32;
    let mut found = None;
    for _ in 0..mach.ncmds {
        let cmd = rd32(&mach.bytes, offset);
        let size = rd32(&mach.bytes, offset + 4) as usize;
        if cmd == LC_UNIXTHREAD {
            if found.is_some() {
                return Err(fail("arm64 kernel has two LC_UNIXTHREAD commands"));
            }
            if size < UNIXTHREAD_PC + 8
                || rd32(&mach.bytes, offset + 8) != ARM_THREAD_STATE64
                || rd32(&mach.bytes, offset + 12) != ARM_THREAD_STATE64_COUNT
            {
                return Err(fail(
                    "arm64 kernel LC_UNIXTHREAD is not an ARM_THREAD_STATE64",
                ));
            }
            found = Some(offset);
        }
        offset += size;
    }
    found.ok_or_else(|| fail("arm64 kernel has no LC_UNIXTHREAD"))
}

fn validate_arm64_kernel(kernel: &MachFile) -> Result<(), String> {
    if kernel.filetype != MH_EXECUTE {
        return Err(fail(&format!(
            "kernel is {}, not MH_EXECUTE",
            file_type_name(kernel.filetype)
        )));
    }
    if kernel.flags & MH_DYLIB_IN_CACHE != 0 {
        return Err(fail("kernel is already marked MH_DYLIB_IN_CACHE"));
    }
    if kernel.cputype != CPU_TYPE_ARM64 {
        return Err(fail(&format!(
            "kernel cpu type 0x{:x} does not match arm64",
            kernel.cputype
        )));
    }
    if kernel.cpusubtype & 0xff == 2 {
        return Err(fail(
            "arm64e kernel is refused: the collection has no authenticated fixups (ADR-167)",
        ));
    }
    let first = kernel
        .first_segment()
        .ok_or_else(|| fail("kernel has no segments"))?;
    if first.name != "__TEXT" || first.cmd_off != 32 {
        return Err(fail("kernel first load command is not __TEXT (C3)"));
    }
    if first.vmaddr % PAGE != 0 {
        return Err(fail("kernel __TEXT is not on a 16 KiB page"));
    }
    if kernel.symtab.as_ref().map(|t| t.nsyms == 0).unwrap_or(true) {
        return Err(fail("kernel is stripped (no symbol table)"));
    }
    for name in KERNEL_EMPTY {
        if let Some(segment) = kernel.segment(name) {
            if segment.vmsize != 0 {
                return Err(fail(&format!(
                    "kernel segment {name} is not empty; arm_vm_init requires it empty"
                )));
            }
        }
    }
    for name in [
        "__TEXT_EXEC",
        "__LAST",
        "__LASTDATA_CONST",
        "__PRELINK_DATA",
        "__PLK_TEXT_EXEC",
        "__PLK_DATA_CONST",
        "__PRELINK_TEXT",
        "__PRELINK_INFO",
    ] {
        if kernel.segment(name).is_none() {
            return Err(fail(&format!(
                "arm64 kernel has no {name} segment (arm_vm_init needs it)"
            )));
        }
    }
    if kernel.segment("__LASTDATA_CONST").map(|s| s.vmsize) == Some(0) {
        return Err(fail("arm64 kernel __LASTDATA_CONST is empty"));
    }
    for segment in &kernel.segments {
        check_segment_fill("kernel", segment)?;
        kernel_class(&segment.name)?;
        if segment.vmaddr % PAGE != 0 {
            return Err(fail(&format!(
                "kernel segment {} is not on a 16 KiB page",
                segment.name
            )));
        }
    }
    find_unixthread(kernel)?;
    Ok(())
}

fn kernel_exports(moved: &Moved) -> Result<HashMap<String, u64>, String> {
    let mut ext = HashMap::new();
    for symbol in moved.mach.symbols()? {
        if symbol.is_stab() || symbol.name.is_empty() || symbol.n_type & N_EXT == 0 {
            continue;
        }
        match symbol.n_type & N_TYPE {
            N_SECT => {
                let value = moved.map_symbol(symbol.n_sect, symbol.n_value)?;
                ext.entry(symbol.name.clone()).or_insert(value);
            }
            N_ABS => {
                ext.entry(symbol.name.clone()).or_insert(symbol.n_value);
            }
            _ => {}
        }
    }
    Ok(ext)
}

/// The address of a symbol of the kext itself, and none for an import; see `own_symbol` of the
/// x86_64 collection for why a relocation is not resolved by name.
fn own_symbol(entry: &ArmKext, symbol: &Symbol) -> Result<Option<u64>, String> {
    Ok(match symbol.n_type & N_TYPE {
        N_SECT => Some(entry.moved.map_symbol(symbol.n_sect, symbol.n_value)?),
        N_ABS => Some(symbol.n_value),
        _ => None,
    })
}

/// What a kext exports to the ones that name it as a library.
fn kext_exports(entry: &ArmKext) -> Result<HashMap<String, u64>, String> {
    let mut out = HashMap::new();
    for symbol in &entry.kext.symbols {
        if symbol.is_stab()
            || symbol.name.is_empty()
            || symbol.n_type & N_EXT == 0
            || symbol.n_type & N_PEXT != 0
            || KEXT_OWN_SYMBOLS.contains(&symbol.name.as_str())
        {
            continue;
        }
        if let Some(value) = own_symbol(entry, symbol)? {
            out.entry(symbol.name.clone()).or_insert(value);
        }
    }
    Ok(out)
}

#[allow(clippy::too_many_arguments)]
fn build_header(
    cpusubtype: u32,
    link: u64,
    hdr_region: u64,
    tops: &[(&str, u64, u64)],
    info_size: u64,
    members: &[(String, u64)],
    chains: (u32, u32),
) -> Result<Vec<u8>, String> {
    let mut commands = Vec::new();
    for (name, va, size) in tops {
        let (maxprot, initprot) = match *name {
            "__TEXT" | "__LINKEDIT" => (VM_PROT_READ, VM_PROT_READ),
            "__TEXT_EXEC" => (
                VM_PROT_READ | VM_PROT_EXECUTE,
                VM_PROT_READ | VM_PROT_EXECUTE,
            ),
            "__PRELINK_TEXT" | "__DATA_CONST" => (VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ),
            _ => (VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE),
        };
        let fileoff = va - link;
        let sections: Vec<(&str, &str, u64, u64, u32)> = if *name == "__PRELINK_INFO" {
            vec![("__PRELINK_INFO", "__info", *va, info_size, fileoff as u32)]
        } else {
            Vec::new()
        };
        append_top_segment(
            &mut commands,
            name,
            *va,
            *size,
            fileoff,
            *size,
            maxprot,
            initprot,
            &sections,
        );
    }
    let mut fixups = vec![0u8; 16];
    put_u32(&mut fixups, 0, LC_DYLD_CHAINED_FIXUPS);
    put_u32(&mut fixups, 4, 16);
    put_u32(&mut fixups, 8, chains.0);
    put_u32(&mut fixups, 12, chains.1);
    commands.extend_from_slice(&fixups);
    for (id, vmaddr) in members {
        append_fileset_entry(&mut commands, id, *vmaddr, *vmaddr - link);
    }
    let mut uuid = vec![0u8; 24];
    put_u32(&mut uuid, 0, LC_UUID);
    put_u32(&mut uuid, 4, 24);
    commands.extend_from_slice(&uuid);
    if 32 + commands.len() as u64 > hdr_region {
        return Err(fail(
            "collection load commands do not fit in the header region",
        ));
    }
    let mut region = vec![0u8; hdr_region as usize];
    put_u32(&mut region, 0, MH_MAGIC_64);
    put_u32(&mut region, 4, CPU_TYPE_ARM64);
    put_u32(&mut region, 8, cpusubtype);
    put_u32(&mut region, 12, MH_FILESET);
    put_u32(&mut region, 16, (tops.len() + members.len() + 2) as u32);
    put_u32(&mut region, 20, commands.len() as u32);
    region[32..32 + commands.len()].copy_from_slice(&commands);
    Ok(region)
}

fn header_estimate(order: &[usize], kexts: &[ArmKext]) -> u64 {
    let mut bytes = 32 + TOP_SEGMENTS.len() * 72 + 80 + 24 + 16;
    bytes += round_up(32 + KERNEL_ID.len() + 1, 8);
    for index in order {
        bytes += round_up(32 + kexts[*index].kext.id.len() + 1, 8);
    }
    align_up_u64(bytes as u64, PAGE)
}

pub(super) fn build(
    kernel_bytes: Vec<u8>,
    kernel_name: &str,
    pseudo_path: Option<&Path>,
    kext_paths: &[PathBuf],
) -> Result<BuildOutput, String> {
    let kernel = MachFile::parse(kernel_name, kernel_bytes)?;
    validate_arm64_kernel(&kernel)?;
    let link = kernel.segments[0].vmaddr;
    let mut km = Moved::new(KERNEL_ID, kernel)?;

    // Symbol sets and pseudo kexts first, at the kernel's old addresses: they
    // decide versions and dependencies; the addresses are taken again after
    // the move.
    let old_ext = {
        let mut ext = HashMap::new();
        for symbol in km.mach.symbols()? {
            if symbol.is_stab() || symbol.name.is_empty() || symbol.n_type & N_EXT == 0 {
                continue;
            }
            if matches!(symbol.n_type & N_TYPE, N_SECT | N_ABS) {
                ext.entry(symbol.name.clone()).or_insert(symbol.n_value);
            }
        }
        ext
    };
    let sets_plist = match km.mach.section("__LINKINFO", "__symbolsets") {
        Some(section) => Some(
            Plist::parse(km.mach.section_bytes(section)?)
                .map_err(|error| fail(&format!("kernel __LINKINFO,__symbolsets: {error}")))?,
        ),
        None if kext_paths.is_empty() => None,
        None => return Err(fail("kernel has no __LINKINFO,__symbolsets section")),
    };
    let sets = match &sets_plist {
        Some(plist) => parse_symbol_sets(plist, &old_ext)?,
        None => SymbolSets {
            sets: HashMap::new(),
            weak_fallback: "_gOSKextUnresolved".to_string(),
        },
    };
    let mut pseudos = load_pseudo(pseudo_path)?;
    check_pseudo_versions(&pseudos, &sets)?;
    let (plain, order) = load_members(kext_paths, CPU_TYPE_ARM64, &mut pseudos, &sets)?;
    let mut kexts = Vec::new();
    for kext in plain {
        for segment in &kext.old_segments {
            kext_class(&kext.id, segment)?;
        }
        if kext
            .old_segments
            .iter()
            .filter(|s| s.name == "__TEXT")
            .count()
            != 1
            || !kext.old_segments.iter().any(|s| s.name == "__LINKEDIT")
        {
            return Err(fail(&format!(
                "kext {}: needs one __TEXT and a __LINKEDIT segment",
                kext.id
            )));
        }
        let moved = Moved::new(&kext.id, kext.mach.clone())?;
        kexts.push(ArmKext {
            kext,
            moved,
            blob: Vec::new(),
            blob_va: 0,
            str_off: 0,
        });
    }

    // Layout.
    let hdr_region = header_estimate(&order, &kexts);
    let mut cursor = Cursor {
        va: link + hdr_region,
    };
    let seg_index = |moved: &Moved, name: &str| moved.mach.segment_index(name);
    let kernel_segments_of = |moved: &Moved, class: Class| -> Vec<usize> {
        let mut list: Vec<usize> = (0..moved.mach.segments.len())
            .filter(|index| {
                kernel_class(&moved.mach.segments[*index].name)
                    .ok()
                    .flatten()
                    == Some(class)
            })
            .collect();
        list.sort_by_key(|index| moved.mach.segments[*index].vmaddr);
        list
    };
    let place_kernel = |km: &mut Moved, cursor: &mut Cursor, class: Class| {
        for index in kernel_segments_of(km, class) {
            let size = km.mach.segments[index].vmsize;
            km.new_va[index] = cursor.place(size);
        }
    };
    let place_empty = |km: &mut Moved, name: &str, va: u64| {
        if let Some(index) = seg_index(km, name) {
            km.new_va[index] = va;
        }
    };
    let place_kexts = |kexts: &mut [ArmKext], cursor: &mut Cursor, class: Class| {
        for index in &order {
            let entry = &mut kexts[*index];
            for (seg, segment) in entry.kext.old_segments.iter().enumerate() {
                if kext_class(&entry.kext.id, segment).ok() == Some(class) {
                    entry.moved.new_va[seg] = cursor.place(segment.vmsize);
                }
            }
        }
    };

    place_kernel(&mut km, &mut cursor, Class::Text);
    let text_end = cursor.here();
    let ptext_va = text_end;
    place_empty(&mut km, "__PRELINK_TEXT", ptext_va);
    place_kexts(&mut kexts, &mut cursor, Class::PrelinkText);
    let ptext_end = cursor.here();

    let placeholder_xml = {
        let entries = order
            .iter()
            .map(|i| kexts[*i].kext.clone())
            .collect::<Vec<_>>();
        let all: Vec<usize> = (0..entries.len()).collect();
        build_prelink_xml(&pseudos, &entries, &all, [0u8; 16], true)
    };
    let xml_len = placeholder_xml.len();
    let info_va = ptext_end;
    let info_region = align_up_u64(xml_len as u64 + 1, PAGE);
    place_empty(&mut km, "__PRELINK_INFO", info_va);
    cursor.va = info_va + info_region;

    let dc_va = cursor.here();
    place_kernel(&mut km, &mut cursor, Class::DataConst);
    let plk_dc = cursor.here();
    place_empty(&mut km, "__PLK_DATA_CONST", plk_dc);
    place_kexts(&mut kexts, &mut cursor, Class::DataConst);
    if cursor.here() == plk_dc {
        cursor.va += PAGE;
    }
    let dc_end = cursor.here();

    let tx_va = cursor.here();
    place_kernel(&mut km, &mut cursor, Class::TextExec);
    let plk_tx = cursor.here();
    place_empty(&mut km, "__PLK_TEXT_EXEC", plk_tx);
    place_kexts(&mut kexts, &mut cursor, Class::TextExec);
    if cursor.here() == plk_tx {
        cursor.va += PAGE;
    }
    let tx_end = cursor.here();

    let data_va = cursor.here();
    place_kernel(&mut km, &mut cursor, Class::Data);
    let plk_data = cursor.here();
    for name in ["__PRELINK_DATA", "__PLK_LLVM_COV", "__PLK_LINKEDIT"] {
        place_empty(&mut km, name, plk_data);
    }
    place_kexts(&mut kexts, &mut cursor, Class::Data);
    let data_end = cursor.here();

    let le_va = cursor.here();
    place_kernel(&mut km, &mut cursor, Class::Linkedit);
    for index in &order {
        let entry = &mut kexts[*index];
        let table = entry.kext.old_symtab.clone();
        let mut symtab = entry
            .kext
            .mach
            .file_slice(table.symoff as u64, table.nsyms as u64 * 16)?
            .to_vec();
        for symbol in &entry.kext.symbols {
            if !symbol.is_stab() && symbol.n_type & N_TYPE == N_SECT {
                let value = entry.moved.map_symbol(symbol.n_sect, symbol.n_value)?;
                put_u64(&mut symtab, symbol.index * 16 + 8, value);
            }
        }
        let strtab = if table.strsize == 0 {
            vec![0u8]
        } else {
            entry
                .kext
                .mach
                .file_slice(table.stroff as u64, table.strsize as u64)?
                .to_vec()
        };
        entry.str_off = symtab.len();
        entry.blob = symtab;
        entry.blob.extend_from_slice(&strtab);
        entry.blob_va = cursor.place(entry.blob.len().max(1) as u64);
        let le = seg_index(&entry.moved, "__LINKEDIT").unwrap();
        entry.moved.new_va[le] = entry.blob_va;
    }
    // The chains (BOOT-TRUST.md section 10): xnu on arm64 moves every address
    // of the collection itself, the kernel's as well as the kexts', and
    // counts each from the collection's header. Their data is the last thing
    // in the link-edit segment; its size depends on the segments' sizes only.
    let chain_frame = chain::Frame {
        header_va: link,
        file_va: link,
        target_base: link,
        end_va: 0,
        page_size: PAGE,
        format: chain::PTR_64_KERNEL_CACHE,
        segment_count: TOP_SEGMENTS.len(),
    };
    let chain_regions = [
        chain::Region {
            index: 0,
            vmaddr: link,
            vmsize: text_end - link,
        },
        chain::Region {
            index: 1,
            vmaddr: ptext_va,
            vmsize: ptext_end - ptext_va,
        },
        chain::Region {
            index: 3,
            vmaddr: dc_va,
            vmsize: dc_end - dc_va,
        },
        chain::Region {
            index: 4,
            vmaddr: tx_va,
            vmsize: tx_end - tx_va,
        },
        chain::Region {
            index: 5,
            vmaddr: data_va,
            vmsize: data_end - data_va,
        },
    ];
    let chain_size = chain::blob_size(&chain_frame, &chain_regions)?;
    let chain_va = cursor.place(chain_size as u64);
    let le_end = cursor.here().max(le_va + PAGE);
    for (index, segment) in km.mach.segments.iter().enumerate() {
        if !km.placed(index) {
            return Err(fail(&format!(
                "kernel segment {} was not placed",
                segment.name
            )));
        }
    }
    let file_len = usize::try_from(le_end - link)
        .map_err(|_| fail("collection file size overflows this host"))?;
    let mut file = vec![0u8; file_len];
    let mut map_lines: Vec<String> = Vec::new();

    // The kernel: bytes, references, header, linkedit, entry.
    km.copy_into(&mut file, link)?;
    let mut klog = Vec::new();
    // Every place that holds an address of the collection, for the chains.
    let mut sites: Vec<u64> = Vec::new();
    let covered = km.apply_splits(&mut file, link, &mut sites, &mut klog)?;
    km.apply_local_relocs(&mut file, link, &covered, &mut sites, &mut klog)?;
    let kernel_ext = kernel_exports(&km)?;
    let mut kheader = km.rewritten_header(link)?;
    let kle = seg_index(&km, "__LINKEDIT")
        .ok_or_else(|| fail("arm64 kernel has no __LINKEDIT segment"))?;
    {
        let old = km.mach.segments[kle].clone();
        let new_fo = km.new_va[kle] - link;
        let shift = |off: u32, size: u64, what: &str| -> Result<u32, String> {
            if size == 0 {
                return Ok(0);
            }
            let off = off as u64;
            if off < old.fileoff || off + size > old.fileoff + old.filesize {
                return Err(fail(&format!("kernel {what} lies outside its __LINKEDIT")));
            }
            u32::try_from(new_fo + (off - old.fileoff))
                .map_err(|_| fail(&format!("kernel {what} offset does not fit in 32 bits")))
        };
        let src = km.mach.file_slice(old.fileoff, old.filesize)?.to_vec();
        let dest = new_fo as usize;
        file[dest..dest + src.len()].copy_from_slice(&src);
        let table = km.mach.symtab.clone().unwrap();
        let symoff = shift(table.symoff, table.nsyms as u64 * 16, "symbol table")?;
        let stroff = shift(table.stroff, table.strsize as u64, "string table")?;
        kheader.set_symtab(symoff, table.nsyms, stroff, table.strsize);
        for symbol in km.mach.symbols()? {
            if !symbol.is_stab() && symbol.n_type & N_TYPE == N_SECT {
                let value = km.map_symbol(symbol.n_sect, symbol.n_value)?;
                put_u64(&mut file, symoff as usize + symbol.index * 16 + 8, value);
            }
        }
        // Applied and stale after the move: relocations, split info and the
        // function starts (offsets from the old __TEXT).
        kheader.clear_relocations();
        for index in 0..kheader.linkedit_data.len() {
            let entry = kheader.linkedit_data[index].clone();
            let keep = !matches!(
                entry.cmd,
                LC_SEGMENT_SPLIT_INFO | LC_FUNCTION_STARTS | LC_DATA_IN_CODE
            );
            let (off, size) = if keep && entry.datasize > 0 {
                (
                    shift(entry.dataoff, entry.datasize as u64, "linkedit data")?,
                    entry.datasize,
                )
            } else {
                (0, 0)
            };
            kheader.set_linkedit_data(index, off, size);
        }
        kheader.set_segment_filesize(kle, old.filesize);
        kheader.set_segment_fileoff(kle, new_fo);
    }
    let thread = find_unixthread(&km.mach)?;
    let pc = rd64(&km.mach.bytes, thread + UNIXTHREAD_PC);
    let new_pc = km
        .map_va(pc)
        .ok_or_else(|| fail(&format!("kernel entry 0x{pc:x} is outside every segment")))?;
    put_u64(&mut kheader.bytes, thread + UNIXTHREAD_PC, new_pc);
    let khdr_len = 32 + kheader.sizeofcmds as usize;
    let kdest = (km.new_va[0] - link) as usize;
    file[kdest..kdest + khdr_len].copy_from_slice(&kheader.bytes[..khdr_len]);
    map_lines.push(format!(
        "  kernel       0x{:016x} entry 0x{new_pc:016x}",
        km.new_va[0]
    ));
    for (index, segment) in km.mach.segments.iter().enumerate() {
        map_lines.push(format!(
            "    {:<17} 0x{:016x} -> 0x{:016x} size 0x{:x}",
            segment.name, segment.vmaddr, km.new_va[index], segment.vmsize
        ));
    }
    map_lines.extend(klog);

    let sets = match &sets_plist {
        Some(plist) => parse_symbol_sets(plist, &kernel_ext)?,
        None => sets,
    };

    // The kexts.
    let dep_index: HashMap<String, usize> = kexts
        .iter()
        .enumerate()
        .map(|(index, entry)| (entry.kext.id.clone(), index))
        .collect();
    let mut exports = Vec::new();
    for entry in &kexts {
        exports.push(kext_exports(entry)?);
    }
    for index in &order {
        let entry = &kexts[*index];
        let id = entry.kext.id.clone();
        let mut visible = HashMap::new();
        for (library, _, _) in &entry.kext.libs {
            if let Some(set) = sets.sets.get(library) {
                for item in &set.entries {
                    insert_import(&mut visible, item.name.clone(), item.value, &id)?;
                }
            } else if let Some(other) = dep_index.get(library) {
                if *other != *index {
                    for (name, value) in &exports[*other] {
                        insert_import(&mut visible, name.clone(), *value, &id)?;
                    }
                }
            }
        }
        let moved = &entry.moved;
        moved.copy_into(&mut file, link)?;
        let mut log = Vec::new();
        let covered = moved.apply_splits(&mut file, link, &mut sites, &mut log)?;
        moved.apply_local_relocs(&mut file, link, &covered, &mut sites, &mut log)?;
        let base = moved.mach.segments[0].vmaddr;
        for reloc in &entry.kext.old_relocs {
            if !reloc.external {
                continue;
            }
            if reloc.kind != 0 || reloc.length != 3 || reloc.pcrel {
                return Err(fail(&format!(
                    "kext {id}: unsupported relocation type {} (length {}, pcrel {}) at 0x{:x}",
                    reloc.kind, reloc.length, reloc.pcrel as u8, reloc.address
                )));
            }
            let site = base + reloc.address;
            let symbol = entry
                .kext
                .symbols
                .get(reloc.symbol_num as usize)
                .filter(|symbol| !symbol.name.is_empty())
                .ok_or_else(|| {
                    fail(&format!(
                        "kext {id}: relocation at 0x{site:x} names no symbol"
                    ))
                })?;
            let target = match own_symbol(entry, symbol)? {
                Some(address) => address,
                None => lookup_visible(
                    &symbol.name,
                    &visible,
                    &entry.kext,
                    &sets,
                    &kernel_ext,
                    symbol.is_weak_ref(),
                )?,
            };
            let new_site = moved.map_va(site).ok_or_else(|| {
                fail(&format!(
                    "kext {id}: relocation at 0x{site:x} is outside every segment"
                ))
            })?;
            let at = (new_site - link) as usize;
            let addend = rd64(&file, at);
            let value = target.wrapping_add(addend);
            put_u64(&mut file, at, value);
            sites.push(new_site);
            log.push(format!(
                "  bind  0x{new_site:016x} {:<48} = 0x{value:016x}",
                symbol.name
            ));
        }
        let text = seg_index(moved, "__TEXT").unwrap();
        let text_va = moved.new_va[text];
        let text_size = moved.mach.segments[text].vmsize;
        let kmod_va = moved
            .map_va(entry.kext.old_kmod_va)
            .ok_or_else(|| fail(&format!("kext {id}: _kmod_info is outside every segment")))?;
        // kmod_info.address is written plain: xnu adds the slide to it by
        // hand when it reads the prelink info, so it is in no chain.
        put_u64(&mut file, (kmod_va - link + KMOD_ADDRESS) as usize, text_va);
        sites.retain(|site| *site != kmod_va + KMOD_ADDRESS);
        put_u64(&mut file, (kmod_va - link + KMOD_SIZE) as usize, text_size);

        let mut header = moved.rewritten_header(link)?;
        let le = seg_index(moved, "__LINKEDIT").unwrap();
        let blob_fo = entry.blob_va - link;
        header.set_segment_fileoff(le, blob_fo);
        header.set_segment_filesize(le, entry.blob.len() as u64);
        header.set_segment_vmsize(le, align_up_u64(entry.blob.len().max(1) as u64, PAGE));
        header.set_symtab(
            blob_fo as u32,
            entry.kext.old_symtab.nsyms,
            (blob_fo + entry.str_off as u64) as u32,
            (entry.blob.len() - entry.str_off) as u32,
        );
        header.clear_relocations();
        for item in 0..header.linkedit_data.len() {
            header.set_linkedit_data(item, 0, 0);
        }
        for item in 0..header.dyld_infos.len() {
            header.clear_dyld_info(item);
        }
        let hdr_len = 32 + header.sizeofcmds as usize;
        let dest = (text_va - link) as usize;
        file[dest..dest + hdr_len].copy_from_slice(&header.bytes[..hdr_len]);
        let bdest = blob_fo as usize;
        file[bdest..bdest + entry.blob.len()].copy_from_slice(&entry.blob);

        map_lines.push(format!(
            "  kext {:<48} 0x{text_va:016x} size 0x{text_size:x} id {id}",
            entry.kext.exec_name
        ));
        for (seg, segment) in moved.mach.segments.iter().enumerate() {
            map_lines.push(format!(
                "    {:<17} 0x{:016x} -> 0x{:016x} size 0x{:x}",
                segment.name, segment.vmaddr, moved.new_va[seg], segment.vmsize
            ));
        }
        map_lines.extend(log);
    }
    for entry in kexts.iter_mut() {
        let text = seg_index(&entry.moved, "__TEXT").unwrap();
        entry.kext.new_base = entry.moved.new_va[text];
        entry.kext.mapped_size = entry.moved.mach.segments[text].vmsize;
        let kmod_va = entry.moved.map_va(entry.kext.old_kmod_va).unwrap();
        entry.kext.delta = kmod_va.wrapping_sub(entry.kext.old_kmod_va);
    }

    // The collection header and the prelink info.
    let mut members = vec![(KERNEL_ID.to_string(), km.new_va[0])];
    for index in &order {
        members.push((kexts[*index].kext.id.clone(), kexts[*index].kext.new_base));
    }
    let tops: Vec<(&str, u64, u64)> = vec![
        ("__TEXT", link, text_end - link),
        ("__PRELINK_TEXT", ptext_va, ptext_end - ptext_va),
        ("__PRELINK_INFO", info_va, info_region),
        ("__DATA_CONST", dc_va, dc_end - dc_va),
        ("__TEXT_EXEC", tx_va, tx_end - tx_va),
        ("__DATA", data_va, data_end - data_va),
        ("__LINKEDIT", le_va, le_end - le_va),
    ];
    let header = build_header(
        km.mach.cpusubtype,
        link,
        hdr_region,
        &tops,
        xml_len as u64 + 1,
        &members,
        ((chain_va - link) as u32, chain_size as u32),
    )?;
    file[..header.len()].copy_from_slice(&header);
    let chain_blob = chain::write(
        &mut file,
        &chain::Frame {
            end_va: le_end,
            ..chain_frame
        },
        &chain_regions,
        &sites,
    )?;
    let chain_at = (chain_va - link) as usize;
    file[chain_at..chain_at + chain_blob.len()].copy_from_slice(&chain_blob);
    let entries = order
        .iter()
        .map(|i| kexts[*i].kext.clone())
        .collect::<Vec<_>>();
    let all: Vec<usize> = (0..entries.len()).collect();
    let write_xml = |file: &mut [u8], kcid: [u8; 16]| -> Result<(), String> {
        let xml = build_prelink_xml(&pseudos, &entries, &all, kcid, false);
        if xml.len() != xml_len {
            return Err(fail(
                "prelink plist changed length between placeholder and final generation",
            ));
        }
        let at = (info_va - link) as usize;
        file[at..at + xml.len()].copy_from_slice(xml.as_bytes());
        file[at + xml.len()] = 0;
        Ok(())
    };
    write_xml(&mut file, [0u8; 16])?;
    let digest = sha256(&file);
    let mut kcid = [0u8; 16];
    kcid.copy_from_slice(&digest[..16]);
    kcid[6] = (kcid[6] & 0x0f) | 0x80;
    kcid[8] = (kcid[8] & 0x3f) | 0x80;
    patch_uuid(&mut file[..hdr_region as usize], kcid)?;
    write_xml(&mut file, kcid)?;
    crate::check::check_collection(&file)?;

    let mut map = format!(
        "collection {} bytes, arm64, header at the link address 0x{link:016x}\n",
        file.len()
    );
    for (name, va, size) in &tops {
        map.push_str(&format!("  {name:<15} 0x{va:016x} size 0x{size:x}\n"));
    }
    for line in map_lines {
        map.push_str(&line);
        map.push('\n');
    }
    let uuid_text = kcid.iter().map(|b| format!("{b:02x}")).collect::<String>();
    let summary = format!(
        "collection: {} members, {} bytes, arm64, KCID {uuid_text}",
        members.len(),
        file.len()
    );
    Ok(BuildOutput {
        bytes: file,
        map,
        summary,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::split::{encode, SplitRef};
    use crate::testkit::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);

    const L: u64 = 0xffff_fe00_0700_4000;
    const KPI_ID: &str = "org.graphyx.testkernel.kpi";
    const KEXT_ID: &str = "org.graphyx.testkext";
    const ADRP: u32 = 0x9000_0000;
    const LDR_OFF12: u32 = 0xf940_0000;
    const BL: u32 = 0x9400_0000;
    const RET: u32 = 0xd65f_03c0;
    const NOP: u32 = 0xd503_201f;

    fn r(kind: u8, from_sect: u32, to_sect: u32, from_off: u64, to_off: u64) -> SplitRef {
        SplitRef {
            kind,
            from_sect,
            to_sect,
            from_off,
            to_off,
        }
    }

    fn dir(tag: &str) -> PathBuf {
        let path = std::env::temp_dir().join(format!(
            "forge-kernelcache-arm64-{}-{}-{}",
            std::process::id(),
            tag,
            NEXT_DIR.fetch_add(1, Ordering::SeqCst)
        ));
        fs::create_dir_all(&path).unwrap();
        path
    }

    fn symbol_sets_xml() -> String {
        format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>SymbolsSets</key><array><dict>\
<key>CFBundleIdentifier</key><string>{KPI_ID}</string>\
<key>CFBundleVersion</key><string>1.0</string>\
<key>OSBundleCompatibleVersion</key><string>1.0</string>\
<key>Symbols</key><array>\
<dict><key>SymbolName</key><string>_tk_print</string></dict>\
<dict><key>SymbolName</key><string>_gOSKextUnresolved</string></dict>\
</array></dict></array>\
<key>WeakRefFallbackSymbol</key><dict><key>SymbolName</key><string>_gOSKextUnresolved</string></dict>\
</dict></plist>"
        )
    }

    fn thread_command(pc: u64) -> Vec<u8> {
        let mut command = vec![0u8; 16 + 68 * 4];
        let len = command.len() as u32;
        put_u32(&mut command, 0, LC_UNIXTHREAD);
        put_u32(&mut command, 4, len);
        put_u32(&mut command, 8, ARM_THREAD_STATE64);
        put_u32(&mut command, 12, ARM_THREAD_STATE64_COUNT);
        put_u64(&mut command, UNIXTHREAD_PC, pc);
        command
    }

    /// An VIRTBOARD-shaped kernel: the segment order and empty prelink segments
    /// of the real link, one reference of each kind the real kernel's split
    /// info carries, and one pointer that only a local relocation describes.
    fn kernel_spec() -> FixtureSpec {
        let text_exec = L + 0x8000;
        let mut code = vec![0u8; 0x40];
        put_u32(
            &mut code,
            0,
            split::adrp(ADRP, text_exec, L + 0x4000).unwrap(),
        );
        put_u32(&mut code, 4, LDR_OFF12);
        put_u32(
            &mut code,
            8,
            split::br26(BL, text_exec + 8, L + 0xc000).unwrap(),
        );
        put_u32(
            &mut code,
            0xc,
            split::adrp(ADRP, text_exec + 0xc, L + 0x10000).unwrap(),
        );
        put_u32(&mut code, 0x10, RET);
        put_u32(&mut code, 0x20, RET);
        let mut dconst = vec![0u8; 0x10];
        put_u64(&mut dconst, 0, text_exec + 0x10);
        put_u64(&mut dconst, 8, L + 0x14000 + 0x20);
        let mut lastdc = vec![0u8; 8];
        put_u64(&mut lastdc, 0, text_exec + 0x10);
        let mut data = vec![0u8; 0x40];
        put_i32(
            &mut data,
            0x10,
            ((text_exec + 0x10) as i64 - (L + 0x14000 + 0x10) as i64) as i32,
        );
        let xml = symbol_sets_xml();
        let empty = |name: &str, va: u64| SegmentSpec::new(name, va, 1, 1, &[]).vmsize(0);
        let splits = encode(&[
            r(split::KIND_ARM64_ADRP, 3, 2, 0, 0),
            r(split::KIND_ARM64_OFF12, 3, 2, 4, 0),
            r(split::KIND_ARM64_BR26, 3, 4, 8, 0),
            r(split::KIND_ARM64_ADRP, 3, 5, 0xc, 0),
            r(split::KIND_POINTER_64, 2, 3, 0, 0x10),
            r(split::KIND_POINTER_64, 5, 3, 0, 0x10),
            r(split::KIND_DELTA_32, 6, 3, 0x10, 0x10),
        ]);
        FixtureSpec {
            cputype: CPU_TYPE_ARM64,
            cpusubtype: 0,
            ..FixtureSpec::new(MH_EXECUTE)
        }
        .segment(SegmentSpec::new("__TEXT", L, 1, 1, &[0u8; 64]).section("__const", 0, 64))
        .segment(
            SegmentSpec::new("__DATA_CONST", L + 0x4000, 3, 1, &dconst).section("__const", 0, 0x10),
        )
        .segment(
            SegmentSpec::new("__TEXT_EXEC", text_exec, 5, 5, &code).code_section("__text", 0, 0x40),
        )
        .segment(
            SegmentSpec::new("__KLD", L + 0xc000, 5, 5, &RET.to_le_bytes())
                .code_section("__text", 0, 4),
        )
        .segment(
            SegmentSpec::new("__LASTDATA_CONST", L + 0x10000, 3, 1, &lastdc).section(
                "__mod_init_func",
                0,
                8,
            ),
        )
        .segment(empty("__LAST", L + 0x14000))
        .segment(SegmentSpec::new("__DATA", L + 0x14000, 3, 3, &data).section("__data", 0, 0x40))
        .segment(empty("__PRELINK_TEXT", L - 0x300_0000))
        .segment(empty("__PRELINK_INFO", L + 0x18000))
        .segment(empty("__PLK_TEXT_EXEC", L + 0x18000))
        .segment(empty("__PRELINK_DATA", L + 0x18000))
        .segment(empty("__PLK_DATA_CONST", L + 0x18000))
        .segment(empty("__PLK_LLVM_COV", L + 0x18000))
        .segment(empty("__PLK_LINKEDIT", L + 0x18000))
        .segment(
            SegmentSpec::new("__LINKINFO", L + 0x18000, 1, 1, xml.as_bytes()).section(
                "__symbolsets",
                0,
                xml.len(),
            ),
        )
        .segment(SegmentSpec::new("__LINKEDIT", L + 0x1c000, 1, 1, &[]))
        .symbol("_tk_print", N_SECT | N_EXT, 3, 0, text_exec + 0x20)
        .symbol(
            "_gOSKextUnresolved",
            N_SECT | N_EXT,
            6,
            0,
            L + 0x14000 + 0x28,
        )
        .locreloc(0x4000, reloc_info(0, false, 3, false, 0))
        .locreloc(0x4008, reloc_info(0, false, 3, false, 0))
        .locreloc(0x10000, reloc_info(0, false, 3, false, 0))
        .uuid([7u8; 16])
        .command(thread_command(text_exec + 0x10))
        .linkedit_blob(LC_SEGMENT_SPLIT_INFO, splits)
    }

    fn kext_binary(with_split: bool) -> Vec<u8> {
        let mut code = vec![0u8; 0x20];
        put_u32(&mut code, 0, split::adrp(ADRP, 0x4000, 0xc000).unwrap());
        put_u32(&mut code, 0x10, RET);
        put_u32(&mut code, 0x14, RET);
        let mut data = vec![0u8; 0x120];
        put_i32(&mut data, 8, 1);
        data[16..24].copy_from_slice(b"testkext");
        data[80..84].copy_from_slice(b"1.0\0");
        put_u64(&mut data, 180, 0x4010);
        put_u64(&mut data, 188, 0x4014);
        put_u64(&mut data, 0x108, 0);
        let mut uuid = [0x20u8; 16];
        uuid[6] = 0x40;
        uuid[8] = 0x80;
        let mut spec = FixtureSpec {
            cputype: CPU_TYPE_ARM64,
            cpusubtype: 0,
            ..FixtureSpec::new(MH_KEXT_BUNDLE)
        }
        .segment(SegmentSpec::new("__TEXT", 0, 5, 5, &[0u8; 32]).section("__cstring", 0, 32))
        .segment(
            SegmentSpec::new("__TEXT_EXEC", 0x4000, 5, 5, &code).code_section("__text", 0, 0x20),
        )
        .segment(
            SegmentSpec::new("__DATA_CONST", 0x8000, 3, 3, &[0u8; 0x10]).section("__got", 0, 0x10),
        )
        .segment(SegmentSpec::new("__DATA", 0xc000, 3, 3, &data).section("__data", 0, 0x120))
        .segment(SegmentSpec::new("__LINKEDIT", 0x10000, 1, 1, &[]))
        .symbol("_tk_print", N_UNDF | N_EXT, 0, 0, 0)
        .symbol("_kmod_info", N_SECT | N_EXT, 4, 0, 0xc000)
        .symbol("_testkext_symbol", N_SECT | N_EXT, 2, 0, 0x4010)
        .extreloc(0x8000, reloc_info(0, false, 3, true, 0))
        .extreloc(0x8008, reloc_info(2, false, 3, true, 0))
        .locreloc(0xc000 + 180, reloc_info(0, false, 3, false, 0))
        .locreloc(0xc000 + 188, reloc_info(0, false, 3, false, 0))
        .locreloc(0xc000 + 0x108, reloc_info(0, false, 3, false, 0))
        .uuid(uuid);
        if with_split {
            spec = spec.linkedit_blob(
                LC_SEGMENT_SPLIT_INFO,
                encode(&[
                    r(split::KIND_ARM64_ADRP, 2, 4, 0, 0),
                    r(split::KIND_POINTER_64, 4, 2, 180, 0x10),
                    r(split::KIND_POINTER_64, 3, 2, 8, 0x10),
                ]),
            );
        }
        spec.build()
    }

    fn write_kext(root: &Path, binary: &[u8]) -> PathBuf {
        let bundle = root.join("testkext.kext");
        fs::create_dir_all(bundle.join("Contents").join("MacOS")).unwrap();
        fs::write(
            bundle.join("Contents").join("Info.plist"),
            format!(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>CFBundleIdentifier</key><string>{KEXT_ID}</string>\
<key>CFBundleVersion</key><string>1.0</string>\
<key>CFBundlePackageType</key><string>KEXT</string>\
<key>CFBundleExecutable</key><string>testkext</string>\
<key>OSBundleLibraries</key><dict><key>{KPI_ID}</key><string>1.0</string></dict>\
</dict></plist>"
            ),
        )
        .unwrap();
        fs::write(
            bundle.join("Contents").join("MacOS").join("testkext"),
            binary,
        )
        .unwrap();
        bundle
    }

    fn write_pseudo(root: &Path) -> PathBuf {
        let contents = root
            .join("PlugIns")
            .join(format!("{KPI_ID}.kext"))
            .join("Contents");
        fs::create_dir_all(&contents).unwrap();
        fs::write(
            contents.join("Info.plist"),
            format!(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict>\
<key>CFBundleIdentifier</key><string>{KPI_ID}</string>\
<key>CFBundleVersion</key><string>1.0</string>\
<key>OSBundleCompatibleVersion</key><string>1.0</string>\
<key>CFBundlePackageType</key><string>KEXT</string>\
</dict></plist>"
            ),
        )
        .unwrap();
        root.join("PlugIns")
    }

    fn build_one(kernel: Vec<u8>, kext: Option<Vec<u8>>) -> Result<BuildOutput, String> {
        let root = dir("kc");
        let pseudo = write_pseudo(&root);
        let kexts = kext
            .map(|binary| vec![write_kext(&root, &binary)])
            .unwrap_or_default();
        build_inner(kernel, "kernel", Some(&pseudo), &kexts, "arm64", false)
    }

    fn at(bytes: &[u8], va: u64) -> usize {
        let _ = bytes;
        (va - L) as usize
    }

    fn adrp_target(insn: u32, pc: u64) -> u64 {
        let imm = (((insn >> 29) & 3) | (((insn >> 5) & 0x7ffff) << 2)) as u64;
        let pages = ((imm << 43) as i64) >> 43;
        ((pc & !0xfff) as i64 + (pages << 12)) as u64
    }

    #[test]
    fn kernel_moves_and_regroups_with_its_references() {
        let out = build_one(kernel_spec().build(), None).unwrap();
        // The file holds every address chained. The test reads what xnu's
        // walk at slide 0 gives, and checks that the file itself differs.
        let walked = crate::check::resolve_chains(&out.bytes).unwrap();
        assert_ne!(walked, out.bytes);
        let top = MachFile::parse("collection", out.bytes.clone()).unwrap();
        assert_eq!(top.linkedit_data.len(), 1);
        assert_eq!(top.linkedit_data[0].cmd, LC_DYLD_CHAINED_FIXUPS);
        let bytes = &walked;
        crate::check::check_collection(&out.bytes).unwrap();
        let top = MachFile::parse("collection", bytes.clone()).unwrap();
        assert_eq!(top.filetype, MH_FILESET);
        assert_eq!(top.segment("__TEXT").unwrap().vmaddr, L);
        let order: Vec<&str> = top.segments.iter().map(|s| s.name.as_str()).collect();
        assert_eq!(order, TOP_SEGMENTS.to_vec());
        let entry = &top.filesets[0];
        assert_eq!(entry.entry_id, "com.apple.kernel");
        assert_eq!(entry.vmaddr, L + PAGE);
        let kernel = MachFile::parse_at("kernel", bytes.clone(), entry.fileoff as usize).unwrap();
        assert_eq!(kernel.flags & MH_DYLIB_IN_CACHE, MH_DYLIB_IN_CACHE);
        let seg = |name: &str| kernel.segment(name).unwrap().vmaddr;
        // __LASTDATA_CONST now follows __DATA_CONST, before __TEXT_EXEC.
        assert_eq!(seg("__LASTDATA_CONST"), seg("__DATA_CONST") + PAGE);
        assert!(seg("__TEXT_EXEC") > seg("__LASTDATA_CONST"));
        assert_eq!(seg("__KLD"), seg("__TEXT_EXEC") + PAGE);
        let text = seg("__TEXT_EXEC");
        // pointers moved with their target, through split info and through
        // the uncovered local relocation
        assert_eq!(rd64(bytes, at(bytes, seg("__DATA_CONST"))), text + 0x10);
        assert_eq!(
            rd64(bytes, at(bytes, seg("__DATA_CONST") + 8)),
            seg("__DATA") + 0x20
        );
        assert_eq!(rd64(bytes, at(bytes, seg("__LASTDATA_CONST"))), text + 0x10);
        // PC-relative code follows its targets
        let insn = rd32(bytes, at(bytes, text));
        assert_eq!(adrp_target(insn, text), seg("__DATA_CONST"));
        assert_eq!(rd32(bytes, at(bytes, text + 4)), LDR_OFF12);
        let insn = rd32(bytes, at(bytes, text + 0xc));
        assert_eq!(adrp_target(insn, text + 0xc), seg("__LASTDATA_CONST"));
        let bl = rd32(bytes, at(bytes, text + 8));
        assert_eq!(bl, split::br26(BL, text + 8, seg("__KLD")).unwrap());
        let delta = rd_i32(bytes, at(bytes, seg("__DATA") + 0x10)) as i64;
        assert_eq!(delta, (text + 0x10) as i64 - (seg("__DATA") + 0x10) as i64);
        // the entry point and the symbols
        let thread = find_unixthread(&kernel).unwrap();
        assert_eq!(rd64(&kernel.bytes, thread + UNIXTHREAD_PC), text + 0x10);
        let symbols = kernel.symbols().unwrap();
        let print = symbols.iter().find(|s| s.name == "_tk_print").unwrap();
        assert_eq!(print.n_value, text + 0x20);
        // the empty prelink segments sit where arm_vm_init looks for them
        assert_eq!(seg("__PLK_TEXT_EXEC"), seg("__LAST"));
        let dc = top.segment("__DATA_CONST").unwrap();
        assert!(seg("__PLK_DATA_CONST") < dc.vmaddr + dc.vmsize);
        assert_eq!(
            kernel.segment("__PRELINK_TEXT").unwrap().vmaddr,
            top.segment("__PRELINK_TEXT").unwrap().vmaddr
        );
        // applied fixups are not left behind
        assert!(kernel
            .linkedit_data
            .iter()
            .all(|entry| entry.cmd != LC_SEGMENT_SPLIT_INFO || entry.datasize == 0));
        assert_eq!(kernel.dysymtab.as_ref().unwrap().nlocrel, 0);
        let again = build_one(kernel_spec().build(), None).unwrap();
        assert_eq!(out.bytes, again.bytes);
    }

    #[test]
    fn kext_segments_land_in_the_kext_ranges_and_bind() {
        let out = build_one(kernel_spec().build(), Some(kext_binary(true))).unwrap();
        let walked = crate::check::resolve_chains(&out.bytes).unwrap();
        let bytes = &walked;
        let top = MachFile::parse("collection", bytes.clone()).unwrap();
        let kernel_entry = &top.filesets[0];
        let kernel =
            MachFile::parse_at("kernel", bytes.clone(), kernel_entry.fileoff as usize).unwrap();
        let entry = top.filesets.iter().find(|e| e.entry_id == KEXT_ID).unwrap();
        let kext = MachFile::parse_at(KEXT_ID, bytes.clone(), entry.fileoff as usize).unwrap();
        let seg = |name: &str| kext.segment(name).unwrap().vmaddr;
        let range = |name: &str| {
            let s = top.segment(name).unwrap();
            (s.vmaddr, s.vmaddr + s.vmsize)
        };
        let last = kernel.segment("__LAST").unwrap().vmaddr;
        assert!(seg("__TEXT_EXEC") >= last && seg("__TEXT_EXEC") < range("__TEXT_EXEC").1);
        let lastdc = kernel.segment("__LASTDATA_CONST").unwrap();
        assert!(seg("__DATA_CONST") >= lastdc.vmaddr + lastdc.vmsize);
        assert!(seg("__DATA_CONST") < range("__DATA_CONST").1);
        assert!(seg("__DATA") >= kernel.segment("__PRELINK_DATA").unwrap().vmaddr);
        assert_eq!(seg("__TEXT"), range("__PRELINK_TEXT").0);
        assert_eq!(entry.vmaddr, seg("__TEXT"));
        let print = kernel.segment("__TEXT_EXEC").unwrap().vmaddr + 0x20;
        assert_eq!(rd64(bytes, at(bytes, seg("__DATA_CONST"))), print);
        // a pointer to an exported symbol of its own, as in a vtable
        assert_eq!(
            rd64(bytes, at(bytes, seg("__DATA_CONST") + 8)),
            seg("__TEXT_EXEC") + 0x10
        );
        let kmod = seg("__DATA");
        assert_eq!(rd64(bytes, at(bytes, kmod + KMOD_ADDRESS)), seg("__TEXT"));
        assert_eq!(
            rd64(bytes, at(bytes, kmod + KMOD_SIZE)),
            kext.segment("__TEXT").unwrap().vmsize
        );
        assert_eq!(
            rd64(bytes, at(bytes, kmod + 180)),
            seg("__TEXT_EXEC") + 0x10
        );
        assert_eq!(
            rd64(bytes, at(bytes, kmod + 188)),
            seg("__TEXT_EXEC") + 0x14
        );
        assert_eq!(rd64(bytes, at(bytes, kmod + 0x108)), seg("__TEXT"));
        let insn = rd32(bytes, at(bytes, seg("__TEXT_EXEC")));
        assert_eq!(adrp_target(insn, seg("__TEXT_EXEC")), seg("__DATA"));
        let symbols = kext.symbols().unwrap();
        let own = symbols
            .iter()
            .find(|s| s.name == "_testkext_symbol")
            .unwrap();
        assert_eq!(own.n_value, seg("__TEXT_EXEC") + 0x10);
        assert!(out.map.contains("bind"));
        assert!(kext.linkedit_data.iter().all(|entry| entry.datasize == 0));
    }

    #[test]
    fn a_static_name_hides_no_import() {
        let mut data = vec![0u8; 0x120];
        put_i32(&mut data, 8, 1);
        let mut uuid = [0x20u8; 16];
        uuid[6] = 0x40;
        uuid[8] = 0x80;
        let kext = FixtureSpec {
            cputype: CPU_TYPE_ARM64,
            cpusubtype: 0,
            ..FixtureSpec::new(MH_KEXT_BUNDLE)
        }
        .segment(SegmentSpec::new("__TEXT", 0, 5, 5, &[0u8; 32]).section("__cstring", 0, 32))
        .segment(
            SegmentSpec::new("__TEXT_EXEC", 0x4000, 5, 5, &[0u8; 0x20])
                .code_section("__text", 0, 0x20),
        )
        .segment(
            SegmentSpec::new("__DATA_CONST", 0x8000, 3, 3, &[0u8; 0x10]).section("__got", 0, 0x10),
        )
        .segment(SegmentSpec::new("__DATA", 0xc000, 3, 3, &data).section("__data", 0, 0x120))
        .segment(SegmentSpec::new("__LINKEDIT", 0x10000, 1, 1, &[]))
        .symbol("_tk_print", N_SECT, 2, 0, 0x4008)
        .symbol("_kmod_info", N_SECT | N_EXT, 4, 0, 0xc000)
        .symbol("_tk_print", N_UNDF | N_EXT, 0, 0, 0)
        .extreloc(0x8000, reloc_info(2, false, 3, true, 0))
        .uuid(uuid)
        .linkedit_blob(
            LC_SEGMENT_SPLIT_INFO,
            encode(&[r(split::KIND_ARM64_OFF12, 2, 4, 0, 0)]),
        )
        .build();
        let out = build_one(kernel_spec().build(), Some(kext)).unwrap();
        let top = MachFile::parse("collection", out.bytes.clone()).unwrap();
        let at = top.filesets[0].fileoff as usize;
        let kernel = MachFile::parse_at("kernel", out.bytes.clone(), at).unwrap();
        let print = kernel.segment("__TEXT_EXEC").unwrap().vmaddr + 0x20;
        assert!(
            out.map.contains(&format!("= 0x{print:016x}")),
            "{}",
            out.map
        );
    }

    #[test]
    fn arm64_inputs_it_cannot_lay_out_are_refused() {
        let mut no_split = kernel_spec();
        no_split.linkedit_blobs.clear();
        let error = build_one(no_split.build(), None).unwrap_err();
        assert!(error.contains("LC_SEGMENT_SPLIT_INFO"), "{error}");

        let arm64e = FixtureSpec {
            cpusubtype: 2,
            ..kernel_spec()
        };
        let error = build_one(arm64e.build(), None).unwrap_err();
        assert!(error.contains("arm64e"), "{error}");

        let mut full_prelink = kernel_spec();
        let index = full_prelink
            .segments
            .iter()
            .position(|s| s.name == "__PRELINK_TEXT")
            .unwrap();
        full_prelink.segments[index] =
            SegmentSpec::new("__PRELINK_TEXT", L - 0x300_0000, 1, 1, &[0u8; 16]);
        let error = build_one(full_prelink.build(), None).unwrap_err();
        assert!(error.contains("not empty"), "{error}");

        let error = build_one(kernel_spec().build(), Some(kext_binary(false))).unwrap_err();
        assert!(error.contains("LC_SEGMENT_SPLIT_INFO"), "{error}");

        let mut odd = kernel_spec();
        odd.segments
            .push(SegmentSpec::new("__ODD", L + 0x40000, 3, 3, &[0u8; 8]));
        let error = build_one(odd.build(), None).unwrap_err();
        assert!(error.contains("__ODD"), "{error}");

        // An ADRP site ld64 relaxed to a NOP, whose distance the move
        // changes, cannot be rewritten and is refused.
        let mut relaxed = kernel_spec();
        let index = relaxed
            .segments
            .iter()
            .position(|s| s.name == "__TEXT_EXEC")
            .unwrap();
        put_u32(&mut relaxed.segments[index].body, 0, NOP);
        let error = build_one(relaxed.build(), None).unwrap_err();
        assert!(error.contains("not an ADRP"), "{error}");

        // Split info sites far outside the image are refused, not overflowed.
        for from_off in [u64::MAX - 2, u64::MAX / 2] {
            let mut crafted = kernel_spec();
            crafted.linkedit_blobs.clear();
            let blob = encode(&[r(split::KIND_POINTER_64, 2, 3, from_off, 0)]);
            let crafted = crafted.linkedit_blob(LC_SEGMENT_SPLIT_INFO, blob);
            let error = build_one(crafted.build(), None).unwrap_err();
            assert!(error.contains("outside the file bytes"), "{error}");
        }
    }

    #[test]
    fn checker_enforces_the_arm_vm_init_ranges() {
        let out = build_one(kernel_spec().build(), Some(kext_binary(true))).unwrap();
        let top = MachFile::parse("collection", out.bytes.clone()).unwrap();
        // Shrink the top-level __TEXT_EXEC so that it ends at the kernel's
        // __LAST: the kext's text is then outside every kext range.
        let mut bytes = out.bytes.clone();
        let tx = top.segment_index("__TEXT_EXEC").unwrap();
        let entry = &top.filesets[0];
        let kernel = MachFile::parse_at("kernel", bytes.clone(), entry.fileoff as usize).unwrap();
        let last = kernel.segment("__LAST").unwrap().vmaddr;
        let start = top.segments[tx].vmaddr;
        put_u64(&mut bytes, top.segments[tx].cmd_off + 32, last - start);
        put_u64(&mut bytes, top.segments[tx].cmd_off + 48, last - start);
        let error = crate::check::check_collection(&bytes).unwrap_err();
        assert!(error.contains("must both be non-empty"), "{error}");

        // A kernel left at the header's address is refused.
        let mut bytes = out.bytes.clone();
        let fse = top.filesets[0].cmd_off;
        put_u64(&mut bytes, fse + 8, L);
        assert!(crate::check::check_collection(&bytes).is_err());
    }
}
