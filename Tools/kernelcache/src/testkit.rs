// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Synthetic Mach-O fixture builder, compiled only for unit tests.

#![allow(dead_code)]

use crate::macho::*;
use crate::util::{put_u32, put_u64, round_up, CPU_TYPE_X86_64, MH_MAGIC_64};

#[derive(Clone)]
pub struct SegmentSpec {
    pub name: String,
    pub vmaddr: u64,
    pub body: Vec<u8>,
    pub maxprot: u32,
    pub initprot: u32,
    pub sections: Vec<(String, usize, usize)>,
    pub section_flags: Vec<u32>,
    pub vmsize: Option<u64>,
}

impl SegmentSpec {
    pub fn new(name: &str, vmaddr: u64, maxprot: u32, initprot: u32, body: &[u8]) -> Self {
        SegmentSpec {
            name: name.to_string(),
            vmaddr,
            maxprot,
            initprot,
            body: body.to_vec(),
            sections: Vec::new(),
            section_flags: Vec::new(),
            vmsize: None,
        }
    }

    pub fn section(mut self, name: &str, offset: usize, size: usize) -> Self {
        self.sections.push((name.to_string(), offset, size));
        self.section_flags.push(0);
        self
    }

    /// A section of instructions (S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS).
    pub fn code_section(mut self, name: &str, offset: usize, size: usize) -> Self {
        self.sections.push((name.to_string(), offset, size));
        self.section_flags.push(0x8000_0400);
        self
    }

    /// The segment's vmsize, instead of its file size rounded to a page.
    pub fn vmsize(mut self, vmsize: u64) -> Self {
        self.vmsize = Some(vmsize);
        self
    }
}

#[derive(Clone)]
pub struct SymbolSpec {
    pub name: String,
    pub n_type: u8,
    pub n_sect: u8,
    pub n_desc: u16,
    pub value: u64,
}

#[derive(Clone, Default)]
pub struct FixtureSpec {
    pub filetype: u32,
    pub cputype: u32,
    pub cpusubtype: u32,
    pub segments: Vec<SegmentSpec>,
    pub symbols: Vec<SymbolSpec>,
    pub extrelocs: Vec<(i32, u32)>,
    pub locrelocs: Vec<(i32, u32)>,
    pub uuid: Option<[u8; 16]>,
    pub flags: u32,
    pub extra_commands: Vec<Vec<u8>>,
    /// linkedit_data_command payloads (cmd, bytes), placed after the
    /// relocations in __LINKEDIT.
    pub linkedit_blobs: Vec<(u32, Vec<u8>)>,
}

impl FixtureSpec {
    pub fn new(filetype: u32) -> FixtureSpec {
        FixtureSpec {
            filetype,
            cputype: CPU_TYPE_X86_64,
            cpusubtype: 3,
            ..Default::default()
        }
    }

    pub fn segment(mut self, segment: SegmentSpec) -> Self {
        self.segments.push(segment);
        self
    }

    pub fn symbol(mut self, name: &str, n_type: u8, n_sect: u8, n_desc: u16, value: u64) -> Self {
        self.symbols.push(SymbolSpec {
            name: name.to_string(),
            n_type,
            n_sect,
            n_desc,
            value,
        });
        self
    }

    pub fn extreloc(mut self, address: i32, info: u32) -> Self {
        self.extrelocs.push((address, info));
        self
    }

    pub fn locreloc(mut self, address: i32, info: u32) -> Self {
        self.locrelocs.push((address, info));
        self
    }

    pub fn uuid(mut self, uuid: [u8; 16]) -> Self {
        self.uuid = Some(uuid);
        self
    }

    pub fn flags(mut self, flags: u32) -> Self {
        self.flags = flags;
        self
    }

    pub fn command(mut self, command: Vec<u8>) -> Self {
        self.extra_commands.push(command);
        self
    }

    pub fn linkedit_blob(mut self, cmd: u32, bytes: Vec<u8>) -> Self {
        self.linkedit_blobs.push((cmd, bytes));
        self
    }

    pub fn build(&self) -> Vec<u8> {
        build_fixture(self)
    }
}

fn build_fixture(spec: &FixtureSpec) -> Vec<u8> {
    let mut cmds_len = 0usize;
    for segment in &spec.segments {
        cmds_len += 72 + segment.sections.len() * 80;
    }
    cmds_len += 24 + 80;
    if spec.uuid.is_some() {
        cmds_len += 24;
    }
    for command in &spec.extra_commands {
        cmds_len += command.len();
    }
    cmds_len += spec.linkedit_blobs.len() * 16;
    let header_len = 32usize;
    let body_start_text = header_len + cmds_len;

    let mut segment_cmd_at = Vec::new();
    let mut load = Vec::with_capacity(cmds_len);
    for segment in &spec.segments {
        segment_cmd_at.push(load.len());
        load.resize(load.len() + 72 + segment.sections.len() * 80, 0);
    }
    let symtab_at = load.len();
    load.resize(load.len() + 24, 0);
    let dysym_at = load.len();
    load.resize(load.len() + 80, 0);
    if let Some(uuid) = spec.uuid {
        let mut command = vec![0u8; 24];
        put_u32(&mut command, 0, LC_UUID);
        put_u32(&mut command, 4, 24);
        command[8..24].copy_from_slice(&uuid);
        load.extend_from_slice(&command);
    }
    for command in &spec.extra_commands {
        load.extend_from_slice(command);
    }
    let blobs_at = load.len();
    load.resize(load.len() + spec.linkedit_blobs.len() * 16, 0);
    assert_eq!(load.len(), cmds_len);

    let last_linkedit = spec
        .segments
        .last()
        .map(|segment| segment.name == "__LINKEDIT")
        .unwrap_or(false);
    let seg_count = spec.segments.len();
    let mut file = vec![0u8; header_len + cmds_len];
    let mut cursor = 0usize;
    let mut layout = Vec::new();
    for (index, segment) in spec.segments.iter().enumerate() {
        let is_text = index == 0;
        let fileoff = if is_text {
            0usize
        } else {
            round_up(cursor, 0x1000)
        };
        let body_start = if is_text { body_start_text } else { fileoff };
        file.resize(body_start + segment.body.len(), 0);
        file[body_start..body_start + segment.body.len()].copy_from_slice(&segment.body);
        cursor = body_start + segment.body.len();
        layout.push((fileoff, body_start));
    }

    // Symbol, string and relocation tables go inside __LINKEDIT when present;
    // otherwise they are appended to the file after the segments.
    let tables_at = if last_linkedit {
        let (fileoff, body_start) = *layout.last().unwrap();
        let _ = fileoff;
        round_up(body_start + spec.segments.last().unwrap().body.len(), 8)
    } else {
        round_up(file.len(), 8)
    };
    file.resize(tables_at, 0);
    let symoff = file.len();
    let mut strtab = vec![0u8; 1];
    for symbol in &spec.symbols {
        let strx = strtab.len() as u32;
        strtab.extend_from_slice(symbol.name.as_bytes());
        strtab.push(0);
        let mut entry = vec![0u8; 16];
        put_u32(&mut entry, 0, strx);
        entry[4] = symbol.n_type;
        entry[5] = symbol.n_sect;
        entry[6..8].copy_from_slice(&symbol.n_desc.to_le_bytes());
        put_u64(&mut entry, 8, symbol.value);
        file.extend_from_slice(&entry);
    }
    let stroff = file.len();
    file.extend_from_slice(&strtab);
    let extreloff = round_up(file.len(), 8);
    file.resize(extreloff, 0);
    for (address, info) in &spec.extrelocs {
        file.extend_from_slice(&address.to_le_bytes());
        file.extend_from_slice(&info.to_le_bytes());
    }
    let locreloff = round_up(file.len(), 8);
    file.resize(locreloff, 0);
    for (address, info) in &spec.locrelocs {
        file.extend_from_slice(&address.to_le_bytes());
        file.extend_from_slice(&info.to_le_bytes());
    }
    for (index, (cmd, bytes)) in spec.linkedit_blobs.iter().enumerate() {
        let at = round_up(file.len(), 8);
        file.resize(at, 0);
        file.extend_from_slice(bytes);
        let command = linkedit_command(*cmd, at as u32, bytes.len() as u32);
        load[blobs_at + index * 16..blobs_at + index * 16 + 16].copy_from_slice(&command);
    }
    let tail_end = file.len();

    for (index, segment) in spec.segments.iter().enumerate() {
        let (fileoff, body_start) = layout[index];
        let filesize = if index == 0 {
            body_start + segment.body.len()
        } else if last_linkedit && index + 1 == seg_count {
            tail_end - body_start
        } else {
            segment.body.len()
        };
        let vmsize = segment
            .vmsize
            .unwrap_or(round_up(filesize.max(1), 0x1000) as u64);
        let at = segment_cmd_at[index];
        put_u32(&mut load, at, LC_SEGMENT_64);
        put_u32(&mut load, at + 4, 72 + segment.sections.len() as u32 * 80);
        load[at + 8..at + 8 + segment.name.len()].copy_from_slice(segment.name.as_bytes());
        put_u64(&mut load, at + 24, segment.vmaddr);
        put_u64(&mut load, at + 32, vmsize);
        put_u64(&mut load, at + 40, fileoff as u64);
        put_u64(&mut load, at + 48, filesize as u64);
        put_u32(&mut load, at + 56, segment.maxprot);
        put_u32(&mut load, at + 60, segment.initprot);
        put_u32(&mut load, at + 64, segment.sections.len() as u32);
        for (sect_index, (name, offset, size)) in segment.sections.iter().enumerate() {
            let base = at + 72 + sect_index * 80;
            load[base..base + name.len()].copy_from_slice(name.as_bytes());
            load[base + 16..base + 16 + segment.name.len()]
                .copy_from_slice(segment.name.as_bytes());
            let addr = if index == 0 {
                segment.vmaddr + (body_start + offset) as u64
            } else {
                segment.vmaddr + *offset as u64
            };
            put_u64(&mut load, base + 32, addr);
            put_u64(&mut load, base + 40, *size as u64);
            put_u32(&mut load, base + 48, (body_start + offset) as u32);
            put_u32(&mut load, base + 64, segment.section_flags[sect_index]);
        }
    }
    put_u32(&mut load, symtab_at, LC_SYMTAB);
    put_u32(&mut load, symtab_at + 4, 24);
    put_u32(&mut load, symtab_at + 8, symoff as u32);
    put_u32(&mut load, symtab_at + 12, spec.symbols.len() as u32);
    put_u32(&mut load, symtab_at + 16, stroff as u32);
    put_u32(&mut load, symtab_at + 20, strtab.len() as u32);
    put_u32(&mut load, dysym_at, LC_DYSYMTAB);
    put_u32(&mut load, dysym_at + 4, 80);
    put_u32(&mut load, dysym_at + 64, extreloff as u32);
    put_u32(&mut load, dysym_at + 68, spec.extrelocs.len() as u32);
    put_u32(&mut load, dysym_at + 72, locreloff as u32);
    put_u32(&mut load, dysym_at + 76, spec.locrelocs.len() as u32);

    let ncmds = seg_count as u32
        + 2
        + spec.uuid.map(|_| 1).unwrap_or(0) as u32
        + spec.extra_commands.len() as u32
        + spec.linkedit_blobs.len() as u32;
    let mut header = vec![0u8; 32];
    put_u32(&mut header, 0, MH_MAGIC_64);
    put_u32(&mut header, 4, spec.cputype);
    put_u32(&mut header, 8, spec.cpusubtype);
    put_u32(&mut header, 12, spec.filetype);
    put_u32(&mut header, 16, ncmds);
    put_u32(&mut header, 20, cmds_len as u32);
    put_u32(&mut header, 24, spec.flags);
    file[..32].copy_from_slice(&header);
    file[32..32 + cmds_len].copy_from_slice(&load);
    file
}

pub fn reloc_info(symbol_num: u32, pcrel: bool, length: u8, external: bool, kind: u32) -> u32 {
    symbol_num
        | ((pcrel as u32) << 24)
        | (((length as u32) & 3) << 25)
        | ((external as u32) << 27)
        | ((kind & 0xf) << 28)
}

pub fn linkedit_command(cmd: u32, dataoff: u32, datasize: u32) -> Vec<u8> {
    let mut command = vec![0u8; 16];
    put_u32(&mut command, 0, cmd);
    put_u32(&mut command, 4, 16);
    put_u32(&mut command, 8, dataoff);
    put_u32(&mut command, 12, datasize);
    command
}

pub fn fileset_entry_command(entry_id: &str, vmaddr: u64, fileoff: u64) -> Vec<u8> {
    let mut command = vec![0u8; 32 + entry_id.len() + 1];
    let command_len = command.len() as u32;
    put_u32(&mut command, 0, LC_FILESET_ENTRY);
    put_u32(&mut command, 4, command_len);
    put_u64(&mut command, 8, vmaddr);
    put_u64(&mut command, 16, fileoff);
    put_u32(&mut command, 24, 32);
    command[32..32 + entry_id.len()].copy_from_slice(entry_id.as_bytes());
    command
}
