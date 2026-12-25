// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! 64-bit little-endian Mach-O parsing and in-place field rewriting. The builder
//! never re-encodes load commands it does not understand: it patches the exact
//! fields xnu and the loader read and leaves every other byte alone.

#![allow(dead_code)]

use crate::util::{cstring, fixed_name, put_u32, put_u64, rd32, rd64, rd_i32, MH_MAGIC_64};

pub const MH_OBJECT: u32 = 1;

pub const LC_SEGMENT_64: u32 = 0x19;
pub const LC_SYMTAB: u32 = 0x2;
pub const LC_DYSYMTAB: u32 = 0xb;
pub const LC_LOAD_DYLIB: u32 = 0xc;
pub const LC_ID_DYLIB: u32 = 0xd;
pub const LC_UUID: u32 = 0x1b;
pub const LC_DYLD_INFO: u32 = 0x22;
pub const LC_DYLD_INFO_ONLY: u32 = 0x8000_0022;
pub const LC_FUNCTION_STARTS: u32 = 0x26;
pub const LC_DATA_IN_CODE: u32 = 0x29;
pub const LC_CODE_SIGNATURE: u32 = 0x1d;
pub const LC_SEGMENT_SPLIT_INFO: u32 = 0x1e;
pub const LC_DYLIB_CODE_SIGN_DRS: u32 = 0x2b;
pub const LC_LINKER_OPTIMIZATION_HINT: u32 = 0x2e;
pub const LC_DYLD_EXPORTS_TRIE: u32 = 0x8000_0033;
pub const LC_DYLD_CHAINED_FIXUPS: u32 = 0x8000_0034;
pub const LC_FILESET_ENTRY: u32 = 0x8000_0035;

pub const N_STAB: u8 = 0xe0;
pub const N_TYPE: u8 = 0x0e;
pub const N_UNDF: u8 = 0x0;
pub const N_ABS: u8 = 0x2;
pub const N_SECT: u8 = 0xe;
pub const N_INDR: u8 = 0xa;
pub const N_EXT: u8 = 0x01;
pub const N_PEXT: u8 = 0x10;
pub const N_WEAK_REF: u16 = 0x0040;
pub const N_WEAK_DEF: u16 = 0x0080;

pub const X86_64_RELOC_UNSIGNED: u32 = 0;
pub const X86_64_RELOC_SIGNED: u32 = 1;
pub const X86_64_RELOC_BRANCH: u32 = 2;
pub const X86_64_RELOC_GOT_LOAD: u32 = 3;
pub const X86_64_RELOC_GOT: u32 = 4;
pub const X86_64_RELOC_SUBTRACTOR: u32 = 5;
pub const X86_64_RELOC_SIGNED_1: u32 = 6;
pub const X86_64_RELOC_SIGNED_2: u32 = 7;
pub const X86_64_RELOC_SIGNED_4: u32 = 8;

#[derive(Clone, Debug)]
pub struct Section {
    pub cmd_off: usize,
    pub index: usize,
    pub sectname: String,
    pub segname: String,
    pub addr: u64,
    pub size: u64,
    pub offset: u32,
    pub align: u32,
    pub reloff: u32,
    pub nreloc: u32,
    pub flags: u32,
    pub reserved1: u32,
    pub reserved2: u32,
    pub reserved3: u32,
}

#[derive(Clone, Debug)]
pub struct Segment {
    pub cmd_off: usize,
    pub index: usize,
    pub name: String,
    pub vmaddr: u64,
    pub vmsize: u64,
    pub fileoff: u64,
    pub filesize: u64,
    pub maxprot: u32,
    pub initprot: u32,
    pub flags: u32,
    pub sections: Vec<Section>,
}

#[derive(Clone, Debug)]
pub struct FilesetEntry {
    pub cmd_off: usize,
    pub vmaddr: u64,
    pub fileoff: u64,
    pub entry_id: String,
}

#[derive(Clone, Debug)]
pub struct Symtab {
    pub cmd_off: usize,
    pub symoff: u32,
    pub nsyms: u32,
    pub stroff: u32,
    pub strsize: u32,
}

#[derive(Clone, Debug)]
pub struct Dysymtab {
    pub cmd_off: usize,
    pub indirectsymoff: u32,
    pub nindirectsyms: u32,
    pub extreloff: u32,
    pub nextrel: u32,
    pub locreloff: u32,
    pub nlocrel: u32,
}

#[derive(Clone, Debug)]
pub struct LinkeditData {
    pub cmd_off: usize,
    pub cmd: u32,
    pub dataoff: u32,
    pub datasize: u32,
}

#[derive(Clone, Debug)]
pub struct DyldInfo {
    pub cmd_off: usize,
    pub pairs: [(u32, u32); 5],
}

#[derive(Clone, Debug)]
pub struct Symbol {
    pub index: usize,
    pub name: String,
    pub n_type: u8,
    pub n_sect: u8,
    pub n_desc: u16,
    pub n_value: u64,
}

impl Symbol {
    pub fn is_stab(&self) -> bool {
        self.n_type & N_STAB != 0
    }

    pub fn is_undef(&self) -> bool {
        !self.is_stab() && self.n_type & N_TYPE == N_UNDF && self.n_type & N_EXT != 0
    }

    pub fn is_defined(&self) -> bool {
        !self.is_stab()
            && matches!(self.n_type & N_TYPE, N_SECT | N_ABS | N_INDR)
            && self.n_type & N_EXT != 0
    }

    pub fn is_defined_any(&self) -> bool {
        !self.is_stab() && matches!(self.n_type & N_TYPE, N_SECT | N_ABS | N_INDR)
    }

    pub fn is_weak_ref(&self) -> bool {
        self.n_desc & N_WEAK_REF != 0
    }
}

#[derive(Clone, Debug)]
pub struct Relocation {
    pub address: u64,
    pub symbol_num: u32,
    pub pcrel: bool,
    pub length: u8,
    pub external: bool,
    pub kind: u32,
}

#[derive(Clone, Debug)]
pub struct MachFile {
    pub id: String,
    pub bytes: Vec<u8>,
    pub cputype: u32,
    pub cpusubtype: u32,
    pub filetype: u32,
    pub ncmds: u32,
    pub sizeofcmds: u32,
    pub flags: u32,
    pub header_offset: usize,
    pub segments: Vec<Segment>,
    pub filesets: Vec<FilesetEntry>,
    pub symtab: Option<Symtab>,
    pub dysymtab: Option<Dysymtab>,
    pub uuid: Option<[u8; 16]>,
    pub linkedit_data: Vec<LinkeditData>,
    pub dyld_infos: Vec<DyldInfo>,
    pub unknown_commands: Vec<(usize, u32)>,
}

fn err(id: &str, what: &str) -> String {
    format!("error: E-KERNELCACHE: {id}: {what}")
}

impl MachFile {
    pub fn parse(id: &str, bytes: Vec<u8>) -> Result<MachFile, String> {
        MachFile::parse_at(id, bytes, 0)
    }

    pub fn parse_at(id: &str, bytes: Vec<u8>, header_offset: usize) -> Result<MachFile, String> {
        if header_offset > bytes.len() || bytes.len() - header_offset < 32 {
            return Err(err(id, "shorter than a Mach-O header"));
        }
        let magic = rd32(&bytes, header_offset);
        if magic != MH_MAGIC_64 {
            return Err(err(
                id,
                &format!("not a 64-bit little-endian Mach-O (magic 0x{magic:08x})"),
            ));
        }
        let cputype = rd32(&bytes, header_offset + 4);
        let cpusubtype = rd32(&bytes, header_offset + 8);
        let filetype = rd32(&bytes, header_offset + 12);
        let ncmds = rd32(&bytes, header_offset + 16);
        let sizeofcmds = rd32(&bytes, header_offset + 20);
        let flags = rd32(&bytes, header_offset + 24);
        let commands_end = header_offset
            .checked_add(32)
            .and_then(|start| start.checked_add(sizeofcmds as usize))
            .filter(|end| *end <= bytes.len())
            .ok_or_else(|| err(id, "load commands run past the end of the file"))?;
        let mut mach = MachFile {
            id: id.to_string(),
            bytes,
            cputype,
            cpusubtype,
            filetype,
            ncmds,
            sizeofcmds,
            flags,
            header_offset,
            segments: Vec::new(),
            filesets: Vec::new(),
            symtab: None,
            dysymtab: None,
            uuid: None,
            linkedit_data: Vec::new(),
            dyld_infos: Vec::new(),
            unknown_commands: Vec::new(),
        };
        let mut offset = header_offset + 32;
        let mut section_index = 0usize;
        for _ in 0..ncmds {
            if offset + 8 > commands_end {
                return Err(err(id, "load command header runs past sizeofcmds"));
            }
            let cmd = rd32(&mach.bytes, offset);
            let cmdsize = rd32(&mach.bytes, offset + 4) as usize;
            if cmdsize < 8 || offset + cmdsize > commands_end {
                return Err(err(
                    id,
                    &format!("load command at {offset} has invalid size {cmdsize}"),
                ));
            }
            let end = offset + cmdsize;
            match cmd {
                LC_SEGMENT_64 => {
                    if cmdsize < 72 {
                        return Err(err(id, "LC_SEGMENT_64 is shorter than 72 bytes"));
                    }
                    let name = fixed_name(&mach.bytes[offset + 8..offset + 24]);
                    let vmaddr = rd64(&mach.bytes, offset + 24);
                    let vmsize = rd64(&mach.bytes, offset + 32);
                    let fileoff = rd64(&mach.bytes, offset + 40);
                    let filesize = rd64(&mach.bytes, offset + 48);
                    let maxprot = rd32(&mach.bytes, offset + 56);
                    let initprot = rd32(&mach.bytes, offset + 60);
                    let nsects = rd32(&mach.bytes, offset + 64) as usize;
                    let segflags = rd32(&mach.bytes, offset + 68);
                    let sections_bytes = nsects
                        .checked_mul(80)
                        .and_then(|bytes| bytes.checked_add(72))
                        .ok_or_else(|| err(id, "section count overflows"))?;
                    if sections_bytes > cmdsize {
                        return Err(err(
                            id,
                            &format!("segment {name} lists {nsects} sections past its command"),
                        ));
                    }
                    let mut sections = Vec::with_capacity(nsects);
                    for number in 0..nsects {
                        let base = offset + 72 + number * 80;
                        let section = Section {
                            cmd_off: base,
                            index: section_index,
                            sectname: fixed_name(&mach.bytes[base..base + 16]),
                            segname: fixed_name(&mach.bytes[base + 16..base + 32]),
                            addr: rd64(&mach.bytes, base + 32),
                            size: rd64(&mach.bytes, base + 40),
                            offset: rd32(&mach.bytes, base + 48),
                            align: rd32(&mach.bytes, base + 52),
                            reloff: rd32(&mach.bytes, base + 56),
                            nreloc: rd32(&mach.bytes, base + 60),
                            flags: rd32(&mach.bytes, base + 64),
                            reserved1: rd32(&mach.bytes, base + 68),
                            reserved2: rd32(&mach.bytes, base + 72),
                            reserved3: rd32(&mach.bytes, base + 76),
                        };
                        sections.push(section);
                        section_index += 1;
                    }
                    let index = mach.segments.len();
                    mach.segments.push(Segment {
                        cmd_off: offset,
                        index,
                        name,
                        vmaddr,
                        vmsize,
                        fileoff,
                        filesize,
                        maxprot,
                        initprot,
                        flags: segflags,
                        sections,
                    });
                }
                LC_SYMTAB => {
                    if cmdsize < 24 {
                        return Err(err(id, "LC_SYMTAB is shorter than 24 bytes"));
                    }
                    let symtab = Symtab {
                        cmd_off: offset,
                        symoff: rd32(&mach.bytes, offset + 8),
                        nsyms: rd32(&mach.bytes, offset + 12),
                        stroff: rd32(&mach.bytes, offset + 16),
                        strsize: rd32(&mach.bytes, offset + 20),
                    };
                    let sym_end = (symtab.symoff as u64)
                        .checked_add(symtab.nsyms as u64 * 16)
                        .ok_or_else(|| err(id, "symbol table overflows"))?;
                    let str_end = symtab.stroff as u64 + symtab.strsize as u64;
                    if sym_end > mach.bytes.len() as u64 || str_end > mach.bytes.len() as u64 {
                        return Err(err(id, "symbol or string table runs past the file"));
                    }
                    mach.symtab = Some(symtab);
                }
                LC_DYSYMTAB => {
                    if cmdsize < 80 {
                        return Err(err(id, "LC_DYSYMTAB is shorter than 80 bytes"));
                    }
                    let table = Dysymtab {
                        cmd_off: offset,
                        indirectsymoff: rd32(&mach.bytes, offset + 56),
                        nindirectsyms: rd32(&mach.bytes, offset + 60),
                        extreloff: rd32(&mach.bytes, offset + 64),
                        nextrel: rd32(&mach.bytes, offset + 68),
                        locreloff: rd32(&mach.bytes, offset + 72),
                        nlocrel: rd32(&mach.bytes, offset + 76),
                    };
                    let ext_end = table.extreloff as u64 + table.nextrel as u64 * 8;
                    let loc_end = table.locreloff as u64 + table.nlocrel as u64 * 8;
                    let ind_end = table.indirectsymoff as u64 + table.nindirectsyms as u64 * 4;
                    if ext_end > mach.bytes.len() as u64
                        || loc_end > mach.bytes.len() as u64
                        || ind_end > mach.bytes.len() as u64
                    {
                        return Err(err(id, "dynamic symbol tables run past the file"));
                    }
                    mach.dysymtab = Some(table);
                }
                LC_UUID => {
                    if cmdsize < 24 {
                        return Err(err(id, "LC_UUID is shorter than 24 bytes"));
                    }
                    let mut uuid = [0u8; 16];
                    uuid.copy_from_slice(&mach.bytes[offset + 8..offset + 24]);
                    mach.uuid = Some(uuid);
                }
                LC_FILESET_ENTRY => {
                    if cmdsize < 32 {
                        return Err(err(id, "LC_FILESET_ENTRY is shorter than 32 bytes"));
                    }
                    let vmaddr = rd64(&mach.bytes, offset + 8);
                    let fileoff = rd64(&mach.bytes, offset + 16);
                    let id_off = rd32(&mach.bytes, offset + 24) as usize;
                    if id_off < 32 || id_off >= cmdsize {
                        return Err(err(id, "LC_FILESET_ENTRY id is outside its command"));
                    }
                    let entry_id = cstring(&mach.bytes, offset + id_off, cmdsize - id_off);
                    if entry_id.is_empty() {
                        return Err(err(id, "LC_FILESET_ENTRY has an empty id"));
                    }
                    mach.filesets.push(FilesetEntry {
                        cmd_off: offset,
                        vmaddr,
                        fileoff,
                        entry_id,
                    });
                }
                LC_CODE_SIGNATURE
                | LC_SEGMENT_SPLIT_INFO
                | LC_FUNCTION_STARTS
                | LC_DATA_IN_CODE
                | LC_DYLIB_CODE_SIGN_DRS
                | LC_LINKER_OPTIMIZATION_HINT
                | LC_DYLD_EXPORTS_TRIE
                | LC_DYLD_CHAINED_FIXUPS => {
                    if cmdsize < 16 {
                        return Err(err(
                            id,
                            &format!("linkedit data command 0x{cmd:x} is short"),
                        ));
                    }
                    mach.linkedit_data.push(LinkeditData {
                        cmd_off: offset,
                        cmd,
                        dataoff: rd32(&mach.bytes, offset + 8),
                        datasize: rd32(&mach.bytes, offset + 12),
                    });
                }
                LC_DYLD_INFO | LC_DYLD_INFO_ONLY => {
                    if cmdsize < 48 {
                        return Err(err(id, "LC_DYLD_INFO is shorter than 48 bytes"));
                    }
                    let mut pairs = [(0u32, 0u32); 5];
                    for (index, pair) in pairs.iter_mut().enumerate() {
                        let base = offset + 8 + index * 8;
                        *pair = (rd32(&mach.bytes, base), rd32(&mach.bytes, base + 4));
                    }
                    mach.dyld_infos.push(DyldInfo {
                        cmd_off: offset,
                        pairs,
                    });
                }
                _ => mach.unknown_commands.push((offset, cmd)),
            }
            offset = end;
        }
        Ok(mach)
    }

    pub fn first_segment(&self) -> Option<&Segment> {
        self.segments.first()
    }

    pub fn segment(&self, name: &str) -> Option<&Segment> {
        self.segments.iter().find(|segment| segment.name == name)
    }

    pub fn segment_index(&self, name: &str) -> Option<usize> {
        self.segments
            .iter()
            .position(|segment| segment.name == name)
    }

    pub fn section(&self, segname: &str, sectname: &str) -> Option<&Section> {
        self.segments
            .iter()
            .flat_map(|segment| segment.sections.iter())
            .find(|section| section.segname == segname && section.sectname == sectname)
    }

    pub fn section_ordinal(&self, ordinal: u32) -> Option<&Section> {
        self.segments
            .iter()
            .flat_map(|segment| segment.sections.iter())
            .find(|section| section.index as u32 + 1 == ordinal)
    }

    pub fn section_bytes<'a>(&'a self, section: &Section) -> Result<&'a [u8], String> {
        let start = section.offset as usize;
        let end = start
            .checked_add(section.size as usize)
            .filter(|end| *end <= self.bytes.len())
            .ok_or_else(|| {
                err(
                    &self.id,
                    &format!(
                        "section {},{} runs past the file",
                        section.segname, section.sectname
                    ),
                )
            })?;
        Ok(&self.bytes[start..end])
    }

    pub fn symbols(&self) -> Result<Vec<Symbol>, String> {
        let table = self
            .symtab
            .as_ref()
            .ok_or_else(|| err(&self.id, "has no LC_SYMTAB"))?;
        let str_start = table.stroff as usize;
        let str_end = str_start + table.strsize as usize;
        let strtab = &self.bytes[str_start..str_end];
        let mut symbols = Vec::with_capacity(table.nsyms as usize);
        for index in 0..table.nsyms as usize {
            let base = table.symoff as usize + index * 16;
            let strx = rd32(&self.bytes, base) as usize;
            let name = if strx == 0 && self.bytes[base] == 0 {
                String::new()
            } else {
                if strx >= strtab.len() {
                    return Err(err(
                        &self.id,
                        "symbol name index runs past the string table",
                    ));
                }
                let tail = &strtab[strx..];
                let len = tail
                    .iter()
                    .position(|byte| *byte == 0)
                    .ok_or_else(|| err(&self.id, "symbol name is not NUL-terminated"))?;
                String::from_utf8_lossy(&tail[..len]).into_owned()
            };
            symbols.push(Symbol {
                index,
                name,
                n_type: self.bytes[base + 4],
                n_sect: self.bytes[base + 5],
                n_desc: u16::from_le_bytes([self.bytes[base + 6], self.bytes[base + 7]]),
                n_value: rd64(&self.bytes, base + 8),
            });
        }
        Ok(symbols)
    }

    /// Finds a defined symbol by name (preferring section-based definitions).
    pub fn find_symbol(&self, name: &str) -> Result<Option<Symbol>, String> {
        let mut found = None;
        for symbol in self.symbols()? {
            if symbol.name == name && symbol.is_defined_any() {
                let is_sect = symbol.n_type & N_TYPE == N_SECT;
                found = Some(symbol);
                if is_sect {
                    break;
                }
            }
        }
        Ok(found)
    }

    pub fn relocations(&self) -> Result<Vec<Relocation>, String> {
        let table = match &self.dysymtab {
            Some(table) => table,
            None => return Ok(Vec::new()),
        };
        let mut out = Vec::new();
        for (offset, count) in [
            (table.extreloff as usize, table.nextrel as usize),
            (table.locreloff as usize, table.nlocrel as usize),
        ] {
            for number in 0..count {
                let base = offset + number * 8;
                if base + 8 > self.bytes.len() {
                    return Err(err(&self.id, "relocation entry runs past the file"));
                }
                let address = rd_i32(&self.bytes, base);
                if address < 0 {
                    return Err(format!(
                        "error: E-KERNELCACHE: {}: scattered relocation at 0x{:x} is not supported",
                        self.id, address as u32
                    ));
                }
                let info = rd32(&self.bytes, base + 4);
                out.push(Relocation {
                    address: address as u64,
                    symbol_num: info & 0x00ff_ffff,
                    pcrel: (info >> 24) & 1 != 0,
                    length: ((info >> 25) & 3) as u8,
                    external: (info >> 27) & 1 != 0,
                    kind: (info >> 28) & 0xf,
                });
            }
        }
        Ok(out)
    }

    pub fn vm_to_file(&self, vmaddr: u64) -> Option<usize> {
        for segment in &self.segments {
            if segment.filesize == 0 {
                continue;
            }
            let end = segment.vmaddr.checked_add(segment.filesize)?;
            if vmaddr >= segment.vmaddr && vmaddr < end {
                let file = (segment.fileoff + (vmaddr - segment.vmaddr)) as usize;
                if file < self.bytes.len() {
                    return Some(file);
                }
            }
        }
        None
    }

    pub fn file_slice(&self, offset: u64, size: u64) -> Result<&[u8], String> {
        let start = usize::try_from(offset).map_err(|_| err(&self.id, "offset overflows"))?;
        let length = usize::try_from(size).map_err(|_| err(&self.id, "size overflows"))?;
        let end = start
            .checked_add(length)
            .filter(|end| *end <= self.bytes.len())
            .ok_or_else(|| {
                err(
                    &self.id,
                    &format!("range {offset}+{size} runs past the file"),
                )
            })?;
        Ok(&self.bytes[start..end])
    }

    pub fn file_slice_mut(&mut self, offset: u64, size: u64) -> Result<&mut [u8], String> {
        let start = usize::try_from(offset).map_err(|_| err(&self.id, "offset overflows"))?;
        let length = usize::try_from(size).map_err(|_| err(&self.id, "size overflows"))?;
        let end = start
            .checked_add(length)
            .filter(|end| *end <= self.bytes.len())
            .ok_or_else(|| {
                err(
                    &self.id,
                    &format!("range {offset}+{size} runs past the file"),
                )
            })?;
        Ok(&mut self.bytes[start..end])
    }

    pub fn set_flags(&mut self, flags: u32) {
        self.flags = flags;
        put_u32(&mut self.bytes, 24, flags);
    }

    pub fn or_flags(&mut self, bits: u32) {
        self.set_flags(self.flags | bits);
    }

    pub fn set_filetype(&mut self, filetype: u32) {
        self.filetype = filetype;
        put_u32(&mut self.bytes, 12, filetype);
    }

    pub fn set_cputype(&mut self, cputype: u32, cpusubtype: u32) {
        self.cputype = cputype;
        self.cpusubtype = cpusubtype;
        put_u32(&mut self.bytes, 4, cputype);
        put_u32(&mut self.bytes, 8, cpusubtype);
    }

    pub fn set_segment_vmaddr(&mut self, index: usize, vmaddr: u64) {
        self.segments[index].vmaddr = vmaddr;
        put_u64(&mut self.bytes, self.segments[index].cmd_off + 24, vmaddr);
    }

    pub fn set_segment_vmsize(&mut self, index: usize, vmsize: u64) {
        self.segments[index].vmsize = vmsize;
        put_u64(&mut self.bytes, self.segments[index].cmd_off + 32, vmsize);
    }

    pub fn set_segment_fileoff(&mut self, index: usize, fileoff: u64) {
        self.segments[index].fileoff = fileoff;
        put_u64(&mut self.bytes, self.segments[index].cmd_off + 40, fileoff);
    }

    pub fn set_segment_filesize(&mut self, index: usize, filesize: u64) {
        self.segments[index].filesize = filesize;
        put_u64(&mut self.bytes, self.segments[index].cmd_off + 48, filesize);
    }

    pub fn set_section_addr(&mut self, seg: usize, sec: usize, addr: u64) {
        let section = &mut self.segments[seg].sections[sec];
        section.addr = addr;
        let cmd_off = section.cmd_off;
        put_u64(&mut self.bytes, cmd_off + 32, addr);
    }

    pub fn set_section_offset(&mut self, seg: usize, sec: usize, offset: u32) {
        let section = &mut self.segments[seg].sections[sec];
        section.offset = offset;
        let cmd_off = section.cmd_off;
        put_u32(&mut self.bytes, cmd_off + 48, offset);
    }

    pub fn set_symtab(&mut self, symoff: u32, nsyms: u32, stroff: u32, strsize: u32) {
        if let Some(table) = self.symtab.as_mut() {
            table.symoff = symoff;
            table.nsyms = nsyms;
            table.stroff = stroff;
            table.strsize = strsize;
            let cmd_off = table.cmd_off;
            put_u32(&mut self.bytes, cmd_off + 8, symoff);
            put_u32(&mut self.bytes, cmd_off + 12, nsyms);
            put_u32(&mut self.bytes, cmd_off + 16, stroff);
            put_u32(&mut self.bytes, cmd_off + 20, strsize);
        }
    }

    pub fn clear_relocations(&mut self) {
        if let Some(table) = self.dysymtab.as_mut() {
            table.extreloff = 0;
            table.nextrel = 0;
            table.locreloff = 0;
            table.nlocrel = 0;
            table.indirectsymoff = 0;
            table.nindirectsyms = 0;
            let cmd_off = table.cmd_off;
            put_u32(&mut self.bytes, cmd_off + 56, 0);
            put_u32(&mut self.bytes, cmd_off + 60, 0);
            put_u32(&mut self.bytes, cmd_off + 64, 0);
            put_u32(&mut self.bytes, cmd_off + 68, 0);
            put_u32(&mut self.bytes, cmd_off + 72, 0);
            put_u32(&mut self.bytes, cmd_off + 76, 0);
        }
    }

    pub fn set_linkedit_data(&mut self, index: usize, dataoff: u32, datasize: u32) {
        let entry = &mut self.linkedit_data[index];
        entry.dataoff = dataoff;
        entry.datasize = datasize;
        let cmd_off = entry.cmd_off;
        put_u32(&mut self.bytes, cmd_off + 8, dataoff);
        put_u32(&mut self.bytes, cmd_off + 12, datasize);
    }

    pub fn clear_dyld_info(&mut self, index: usize) {
        for pair in self.dyld_infos[index].pairs.iter_mut() {
            *pair = (0, 0);
        }
        let cmd_off = self.dyld_infos[index].cmd_off;
        for pair_index in 0..5 {
            let base = cmd_off + 8 + pair_index * 8;
            put_u32(&mut self.bytes, base, 0);
            put_u32(&mut self.bytes, base + 4, 0);
        }
    }

    pub fn set_linkedit_data_for_cmd(&mut self, cmd: u32, dataoff: u32, datasize: u32) {
        let indices: Vec<usize> = self
            .linkedit_data
            .iter()
            .enumerate()
            .filter(|(_, entry)| entry.cmd == cmd)
            .map(|(index, _)| index)
            .collect();
        for index in indices {
            self.set_linkedit_data(index, dataoff, datasize);
        }
    }

    pub fn patch_symtab_value(&mut self, index: usize, value: u64) -> Result<(), String> {
        let table = self
            .symtab
            .as_ref()
            .ok_or_else(|| err(&self.id, "has no LC_SYMTAB"))?
            .clone();
        let entry = table.symoff as usize + index * 16;
        if entry + 16 > self.bytes.len() {
            return Err(err(&self.id, "symbol index runs past the symbol table"));
        }
        put_u64(&mut self.bytes, entry + 8, value);
        Ok(())
    }

    pub fn patch_symtab_symbol(&mut self, index: usize, value: u64, n_type: u8, n_desc: u16) {
        if let Some(table) = &self.symtab {
            let entry = table.symoff as usize + index * 16;
            put_u64(&mut self.bytes, entry + 8, value);
            self.bytes[entry + 4] = n_type;
            self.bytes[entry + 6..entry + 8].copy_from_slice(&n_desc.to_le_bytes());
        }
    }

    pub fn set_uuid(&mut self, uuid: [u8; 16]) {
        if let Some(existing) = self.uuid {
            let _ = existing;
        }
        let mut offset = self.header_offset + 32;
        for _ in 0..self.ncmds {
            let cmd = rd32(&self.bytes, offset);
            let size = rd32(&self.bytes, offset + 4) as usize;
            if cmd == LC_UUID && size >= 24 {
                self.bytes[offset + 8..offset + 24].copy_from_slice(&uuid);
                self.uuid = Some(uuid);
                return;
            }
            offset += size;
        }
    }
}
