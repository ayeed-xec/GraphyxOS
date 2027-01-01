// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Structural checker for MH_FILESET kernel collections (design section 7).

use std::collections::{BTreeMap, BTreeSet};

use crate::macho::*;
use crate::plist::Plist;
use crate::util::{
    rd32, rd64, rd_i32, CPU_TYPE_ARM64, CPU_TYPE_X86_64, MH_DYLIB_IN_CACHE, MH_EXECUTE, MH_FILESET,
    MH_KEXT_BUNDLE, MH_MAGIC_64, PAGE_SIZE, VM_PROT_EXECUTE, VM_PROT_READ, VM_PROT_WRITE,
    X86_KERNEL_BASE,
};

const FOUR_GIB: u64 = 0x1_0000_0000;
const COLLECTION: &str = "collection";
const MAX_IMAGE_SIZE: u64 = 0x1_0000_0000;
const S_ATTR_PURE_INSTRUCTIONS: u32 = 0x8000_0000;
const S_ATTR_SOME_INSTRUCTIONS: u32 = 0x0000_0400;

fn bad(what: &str) -> String {
    format!("error: E-KERNELCACHE: check: {what}")
}

fn dict_get<'a>(dict: &'a [(String, Plist)], key: &str) -> Option<&'a Plist> {
    dict.iter()
        .find(|(name, _)| name == key)
        .map(|(_, value)| value)
}

fn as_dict(plist: &Plist) -> Option<&[(String, Plist)]> {
    match plist {
        Plist::Dict(dict) => Some(dict),
        _ => None,
    }
}

fn as_string(plist: &Plist) -> Option<&str> {
    match plist {
        Plist::String(text) => Some(text),
        _ => None,
    }
}

fn as_u64(plist: &Plist) -> Option<u64> {
    match plist {
        Plist::Integer(value) | Plist::HexInteger(value) => Some(*value),
        _ => None,
    }
}

fn find_header(bytes: &[u8]) -> Result<usize, String> {
    let mut found: Option<usize> = None;
    let mut offset = 0usize;
    while offset + 32 <= bytes.len() {
        if rd32(bytes, offset) == MH_MAGIC_64 && rd32(bytes, offset + 12) == MH_FILESET {
            if found.is_some() {
                return Err(bad("more than one page-aligned MH_FILESET header"));
            }
            found = Some(offset);
        }
        offset += PAGE_SIZE;
    }
    found.ok_or_else(|| bad("no page-aligned MH_FILESET header found"))
}

fn check_segment_mapping(
    id: &str,
    segment: &Segment,
    base: u64,
    file_len: usize,
) -> Result<(), String> {
    if segment.vmaddr < base {
        return Err(bad(&format!(
            "{id}: segment {} vmaddr 0x{:x} is below K_base",
            segment.name, segment.vmaddr
        )));
    }
    let pa = segment.vmaddr - base;
    if segment.fileoff != pa {
        return Err(bad(&format!(
            "{id}: segment {} fileoff 0x{:x} != VA - K_base 0x{pa:x}",
            segment.name, segment.fileoff
        )));
    }
    if segment.filesize > segment.vmsize {
        return Err(bad(&format!(
            "{id}: segment {} filesize exceeds vmsize",
            segment.name
        )));
    }
    let end_pa = pa
        .checked_add(segment.vmsize)
        .ok_or_else(|| bad(&format!("{id}: segment {} address overflows", segment.name)))?;
    if end_pa > FOUR_GIB {
        return Err(bad(&format!(
            "{id}: segment {} ends at physical 0x{end_pa:x}, not below 4 GiB",
            segment.name
        )));
    }
    let file_end = segment
        .fileoff
        .checked_add(segment.filesize)
        .ok_or_else(|| {
            bad(&format!(
                "{id}: segment {} file range overflows",
                segment.name
            ))
        })?;
    if file_end > file_len as u64 {
        return Err(bad(&format!(
            "{id}: segment {} file range runs past the file",
            segment.name
        )));
    }
    if !segment.vmaddr.is_multiple_of(PAGE_SIZE as u64)
        || !segment.fileoff.is_multiple_of(PAGE_SIZE as u64)
    {
        return Err(bad(&format!(
            "{id}: segment {} is not page-aligned",
            segment.name
        )));
    }
    for section in &segment.sections {
        if section.size == 0 {
            continue;
        }
        let kind = section.flags & 0xff;
        let zerofill = kind == 0x1 || kind == 0xc || kind == 0x12;
        if section.addr < segment.vmaddr
            || section.addr.checked_add(section.size).is_none()
            || section.addr + section.size > segment.vmaddr + segment.vmsize
        {
            return Err(bad(&format!(
                "{id}: section {},{} lies outside segment {}",
                section.segname, section.sectname, segment.name
            )));
        }
        if zerofill {
            continue;
        }
        if section.offset == 0 {
            return Err(bad(&format!(
                "{id}: section {},{} has no file offset",
                section.segname, section.sectname
            )));
        }
        if section.addr < base || section.offset as u64 != section.addr - base {
            return Err(bad(&format!(
                "{id}: section {},{} offset 0x{:x} != VA - K_base",
                section.segname, section.sectname, section.offset
            )));
        }
        let end = section.offset as u64 + section.size;
        if end > file_len as u64
            || (section.offset as u64) < segment.fileoff
            || end > segment.fileoff + segment.filesize
        {
            return Err(bad(&format!(
                "{id}: section {},{} file range lies outside segment {}",
                section.segname, section.sectname, segment.name
            )));
        }
    }
    Ok(())
}

fn check_segment_overlaps(segments: &[(&str, &Segment)]) -> Result<(), String> {
    for (i, (id_a, a)) in segments.iter().enumerate() {
        for (id_b, b) in segments.iter().skip(i + 1) {
            // The segments of the collection hold those of its members; any other two are apart.
            let members = *id_a != COLLECTION && *id_b != COLLECTION;
            if members && ranges_overlap(a.vmaddr, a.vmsize, b.vmaddr, b.vmsize) {
                return Err(bad(&format!(
                    "{id_a}: segment {} overlaps {id_b}: segment {}",
                    a.name, b.name
                )));
            }
            let a_delta = a.fileoff as i128 - a.vmaddr as i128;
            let b_delta = b.fileoff as i128 - b.vmaddr as i128;
            let va_overlap = a.vmaddr < b.vmaddr + b.vmsize && b.vmaddr < a.vmaddr + a.vmsize;
            let file_overlap =
                a.fileoff < b.fileoff + b.filesize && b.fileoff < a.fileoff + a.filesize;
            if va_overlap && a_delta != b_delta {
                return Err(bad(&format!(
                    "{id_a}: segment {} overlaps {id_b}: segment {} with a different VA/file mapping",
                    a.name, b.name
                )));
            }
            if file_overlap && a_delta != b_delta {
                return Err(bad(&format!(
                    "{id_a}: segment {} overlaps {id_b}: segment {} in the file with a different VA mapping",
                    a.name, b.name
                )));
            }
        }
    }
    Ok(())
}

fn check_prelink_info(
    top: &MachFile,
    bytes: &[u8],
    base: u64,
    members: &BTreeMap<String, MemberInfo>,
) -> Result<(), String> {
    let info = top
        .segment("__PRELINK_INFO")
        .ok_or_else(|| bad("collection has no top-level __PRELINK_INFO"))?;
    if info.maxprot != VM_PROT_READ | VM_PROT_WRITE || info.initprot != VM_PROT_READ | VM_PROT_WRITE
    {
        return Err(bad("top-level __PRELINK_INFO protections are not rw-/rw-"));
    }
    let section = top
        .section("__PRELINK_INFO", "__info")
        .ok_or_else(|| bad("top-level __PRELINK_INFO has no __info section"))?;
    if section.size == 0 {
        return Err(bad("top-level __PRELINK_INFO,__info is empty"));
    }
    let start = section.offset as usize;
    let end = start
        .checked_add(section.size as usize)
        .filter(|end| *end <= bytes.len())
        .ok_or_else(|| bad("__PRELINK_INFO,__info runs past the file"))?;
    let raw = &bytes[start..end];
    let nuls = raw.iter().rev().take_while(|byte| **byte == 0).count();
    if nuls == 0 {
        return Err(bad("__PRELINK_INFO,__info is not NUL-terminated"));
    }
    let plist = Plist::parse(&raw[..raw.len() - nuls])
        .map_err(|error| bad(&format!("__PRELINK_INFO,__info does not parse: {error}")))?;
    let root = as_dict(&plist).ok_or_else(|| bad("prelink plist root is not a dictionary"))?;
    if let Some(Plist::Data(kcid)) = dict_get(root, "_PrelinkKCID") {
        if kcid.len() != 16 {
            return Err(bad(&format!(
                "_PrelinkKCID is {} bytes, expected 16",
                kcid.len()
            )));
        }
        let header_uuid = top
            .uuid
            .ok_or_else(|| bad("collection header has no LC_UUID"))?;
        if kcid.as_slice() != header_uuid {
            return Err(bad("_PrelinkKCID does not equal the collection LC_UUID"));
        }
    } else {
        return Err(bad("prelink plist has no 16-byte _PrelinkKCID"));
    }
    let entries = match dict_get(root, "_PrelinkInfoDictionary") {
        Some(Plist::Array(entries)) => entries,
        _ => return Err(bad("prelink plist has no _PrelinkInfoDictionary array")),
    };
    check_forbidden_keys(&plist)?;

    let mut ids = BTreeSet::new();
    let mut executable_entries = BTreeSet::new();
    for entry in entries {
        let dict =
            as_dict(entry).ok_or_else(|| bad("prelink dictionary entry is not a dictionary"))?;
        let id = dict_get(dict, "CFBundleIdentifier")
            .and_then(as_string)
            .ok_or_else(|| bad("prelink entry has no CFBundleIdentifier"))?
            .to_string();
        if !ids.insert(id.clone()) {
            return Err(bad(&format!("duplicate prelink entry id {id}")));
        }
        let libraries = dict_get(dict, "OSBundleLibraries");
        if let Some(libraries) = libraries {
            let libraries = as_dict(libraries).ok_or_else(|| {
                bad(&format!(
                    "prelink entry {id}: OSBundleLibraries is not a dict"
                ))
            })?;
            for (library, _) in libraries {
                if library == "com.apple.kernel" {
                    return Err(bad(&format!(
                        "prelink entry {id} depends on com.apple.kernel"
                    )));
                }
            }
        }
        let load = match dict_get(dict, "_PrelinkExecutableLoadAddr") {
            Some(value) => as_u64(value).ok_or_else(|| {
                bad(&format!(
                    "prelink entry {id}: _PrelinkExecutableLoadAddr is not an integer"
                ))
            })?,
            None => {
                if dict_get(dict, "_PrelinkExecutableSize").is_some()
                    || dict_get(dict, "_PrelinkKmodInfo").is_some()
                {
                    return Err(bad(&format!(
                        "codeless prelink entry {id} has executable keys"
                    )));
                }
                continue;
            }
        };
        if load == 0x7fff_ffff_ffff_ffff {
            continue;
        }
        if let Some(source) = dict_get(dict, "_PrelinkExecutableSourceAddr") {
            let source = as_u64(source).ok_or_else(|| {
                bad(&format!(
                    "prelink entry {id}: _PrelinkExecutableSourceAddr is not an integer"
                ))
            })?;
            if source != load {
                return Err(bad(&format!(
                    "prelink entry {id}: SourceAddr 0x{source:x} != LoadAddr 0x{load:x}"
                )));
            }
        }
        let size = dict_get(dict, "_PrelinkExecutableSize")
            .and_then(as_u64)
            .ok_or_else(|| bad(&format!("prelink entry {id} has no _PrelinkExecutableSize")))?;
        if size >= MAX_IMAGE_SIZE {
            return Err(bad(&format!(
                "prelink entry {id}: _PrelinkExecutableSize 0x{size:x} is not below 2^32"
            )));
        }
        let kmod_va = dict_get(dict, "_PrelinkKmodInfo")
            .and_then(as_u64)
            .ok_or_else(|| bad(&format!("prelink entry {id} has no _PrelinkKmodInfo")))?;
        let member = members.get(&id).ok_or_else(|| {
            bad(&format!(
                "prelink entry {id} has LoadAddr 0x{load:x} but no fileset member"
            ))
        })?;
        if member.vmaddr != load {
            return Err(bad(&format!(
                "prelink entry {id}: LoadAddr 0x{load:x} != member header VA 0x{:x}",
                member.vmaddr
            )));
        }
        if member.mapped_size != size {
            return Err(bad(&format!(
                "prelink entry {id}: Size 0x{size:x} != mapped image size 0x{:x}",
                member.mapped_size
            )));
        }
        executable_entries.insert(id.clone());
        let kmod_segment = member
            .mach
            .segments
            .iter()
            .find(|segment| {
                kmod_va >= segment.vmaddr && kmod_va < segment.vmaddr.saturating_add(segment.vmsize)
            })
            .ok_or_else(|| {
                bad(&format!(
                    "prelink entry {id}: KmodInfo 0x{kmod_va:x} is not in a member segment"
                ))
            })?;
        if kmod_segment.initprot & VM_PROT_WRITE == 0 {
            return Err(bad(&format!(
                "prelink entry {id}: KmodInfo is not in a writable segment"
            )));
        }
        let kmod_off = kmod_va
            .checked_sub(base)
            .and_then(|offset| usize::try_from(offset).ok())
            .ok_or_else(|| bad(&format!("prelink entry {id}: KmodInfo address overflows")))?;
        if kmod_off + 196 > bytes.len() {
            return Err(bad(&format!(
                "prelink entry {id}: kmod_info runs past the file"
            )));
        }
        let kmod = &bytes[kmod_off..kmod_off + 196];
        if rd_i32(kmod, 8) != 1 {
            return Err(bad(&format!(
                "prelink entry {id}: kmod_info info_version is {}, expected 1",
                rd_i32(kmod, 8)
            )));
        }
        let address = rd64(kmod, 156);
        let kmod_size = rd64(kmod, 164);
        if address != load {
            return Err(bad(&format!(
                "prelink entry {id}: kmod_info address 0x{address:x} != LoadAddr 0x{load:x}"
            )));
        }
        if kmod_size != size {
            return Err(bad(&format!(
                "prelink entry {id}: kmod_info size 0x{kmod_size:x} != Size 0x{size:x}"
            )));
        }
        for (field, offset) in [("start", 180usize), ("stop", 188usize)] {
            let pointer = rd64(kmod, offset);
            if pointer == 0 {
                continue;
            }
            if !member.points_into_executable(pointer) {
                return Err(bad(&format!(
                    "prelink entry {id}: kmod_info {field} 0x{pointer:x} does not point into an executable section"
                )));
            }
        }
    }

    for id in members.keys() {
        if id == "com.apple.kernel" {
            continue;
        }
        if !executable_entries.contains(id) {
            return Err(bad(&format!(
                "fileset kext {id} has no prelink entry with _PrelinkExecutableLoadAddr"
            )));
        }
    }
    for entry in entries {
        let dict = as_dict(entry).unwrap();
        let id = dict_get(dict, "CFBundleIdentifier")
            .and_then(as_string)
            .unwrap();
        if let Some(libraries) = dict_get(dict, "OSBundleLibraries").and_then(as_dict) {
            for (library, _) in libraries {
                if !ids.contains(library) {
                    return Err(bad(&format!(
                        "prelink entry {id}: library {library} is not a prelink entry"
                    )));
                }
            }
        }
    }
    Ok(())
}

fn check_forbidden_keys(plist: &Plist) -> Result<(), String> {
    match plist {
        Plist::Dict(dict) => {
            for (key, value) in dict {
                if key == "_PrelinkLinkKASLROffsets" || key == "_BootKCID" || key == "ModuleIndex" {
                    return Err(bad(&format!("collection contains forbidden key {key}")));
                }
                check_forbidden_keys(value)?;
            }
        }
        Plist::Array(items) => {
            for item in items {
                check_forbidden_keys(item)?;
            }
        }
        _ => {}
    }
    Ok(())
}

struct MemberInfo {
    vmaddr: u64,
    mapped_size: u64,
    mach: MachFile,
}

impl MemberInfo {
    fn points_into_executable(&self, va: u64) -> bool {
        for segment in &self.mach.segments {
            if segment.initprot & VM_PROT_EXECUTE == 0 {
                continue;
            }
            for section in &segment.sections {
                if section.flags & (S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS) != 0
                    && va >= section.addr
                    && va < section.addr.saturating_add(section.size)
                {
                    return true;
                }
            }
        }
        false
    }
}

fn check_member_linkedit(id: &str, mach: &MachFile, file_len: usize) -> Result<(), String> {
    let linkedit = mach
        .segment("__LINKEDIT")
        .ok_or_else(|| bad(&format!("{id}: has no __LINKEDIT segment")))?;
    if let Some(table) = &mach.symtab {
        let sym_bytes = table.nsyms as u64 * 16;
        let sym_addr = linkedit.vmaddr as i128 + table.symoff as i128 - linkedit.fileoff as i128;
        if sym_addr < linkedit.vmaddr as i128
            || sym_addr + sym_bytes as i128 > linkedit.vmaddr as i128 + linkedit.vmsize as i128
        {
            return Err(bad(&format!(
                "{id}: symbol table address computed as in C8 is outside __LINKEDIT"
            )));
        }
        let sym_end = table.symoff as u64 + sym_bytes;
        if (table.symoff as u64) < linkedit.fileoff
            || sym_end > linkedit.fileoff + linkedit.filesize
            || sym_end > file_len as u64
        {
            return Err(bad(&format!(
                "{id}: LC_SYMTAB symoff is not inside the member's __LINKEDIT mapping"
            )));
        }
        let str_end = table.stroff as u64 + table.strsize as u64;
        if (table.stroff as u64) < linkedit.fileoff
            || str_end > linkedit.fileoff + linkedit.filesize
            || str_end > file_len as u64
        {
            return Err(bad(&format!(
                "{id}: LC_SYMTAB stroff is not inside the member's __LINKEDIT mapping"
            )));
        }
    } else if id != "com.apple.kernel" {
        return Err(bad(&format!("{id}: missing LC_SYMTAB")));
    }
    for entry in &mach.linkedit_data {
        if entry.cmd == LC_DYLD_CHAINED_FIXUPS {
            return Err(bad(&format!("{id}: has LC_DYLD_CHAINED_FIXUPS")));
        }
        if entry.datasize == 0 {
            continue;
        }
        let end = entry.dataoff as u64 + entry.datasize as u64;
        if end > file_len as u64
            || (entry.dataoff as u64) < linkedit.fileoff
            || end > linkedit.fileoff + linkedit.filesize
        {
            return Err(bad(&format!(
                "{id}: linkedit data 0x{:x} lies outside __LINKEDIT",
                entry.cmd
            )));
        }
    }
    Ok(())
}

fn check_member(
    id: &str,
    entry: &FilesetEntry,
    bytes: &[u8],
    base: u64,
    cputype: u32,
    is_kernel: bool,
) -> Result<MemberInfo, String> {
    if entry.vmaddr < base || entry.fileoff != entry.vmaddr - base {
        return Err(bad(&format!(
            "{id}: fileset entry vmaddr/fileoff do not follow VA - K_base"
        )));
    }
    let offset = usize::try_from(entry.fileoff)
        .map_err(|_| bad(&format!("{id}: fileset entry fileoff overflows")))?;
    if offset + 32 > bytes.len() {
        return Err(bad(&format!("{id}: fileset entry runs past the file")));
    }
    let mach = MachFile::parse_at(id, bytes.to_vec(), offset)?;
    if mach.flags & MH_DYLIB_IN_CACHE == 0 {
        return Err(bad(&format!("{id}: member header lacks MH_DYLIB_IN_CACHE")));
    }
    if mach.cputype != cputype {
        return Err(bad(&format!(
            "{id}: member cputype differs from the collection"
        )));
    }
    let expected_type = if is_kernel {
        MH_EXECUTE
    } else {
        MH_KEXT_BUNDLE
    };
    if mach.filetype != expected_type {
        return Err(bad(&format!(
            "{id}: member filetype {} does not match {}",
            filetype_name(mach.filetype),
            filetype_name(expected_type)
        )));
    }
    if is_kernel
        && (mach.segments.first().map(|segment| segment.name.as_str()) != Some("__TEXT")
            || rd32(&mach.bytes, mach.header_offset + 32) != LC_SEGMENT_64)
    {
        return Err(bad("kernel member's first load command is not __TEXT (C3)"));
    }
    let uuid = mach
        .uuid
        .ok_or_else(|| bad(&format!("{id}: member has no LC_UUID")))?;
    if uuid.iter().all(|byte| *byte == 0) {
        return Err(bad(&format!("{id}: member LC_UUID is all zeroes")));
    }
    if !is_kernel {
        let version = uuid[6] >> 4;
        if version == 0 || version > 8 || uuid[8] & 0xc0 != 0x80 {
            return Err(bad(&format!("{id}: member LC_UUID is malformed")));
        }
    }
    for segment in &mach.segments {
        check_segment_mapping(id, segment, base, bytes.len())?;
    }
    check_member_linkedit(id, &mach, bytes.len())?;
    for segment in &mach.segments {
        for section in &segment.sections {
            if section.sectname == "__kalloc_type" || section.sectname == "__kalloc_var" {
                let data_const = mach.segment("__DATA_CONST").ok_or_else(|| {
                    bad(&format!(
                        "{id}: kalloc section on a member without __DATA_CONST"
                    ))
                })?;
                if segment.name != "__DATA_CONST"
                    || section.addr < data_const.vmaddr
                    || section.addr + section.size > data_const.vmaddr + data_const.vmsize
                {
                    return Err(bad(&format!(
                        "{id}: {} section lies outside the member's mapped __DATA_CONST",
                        section.sectname
                    )));
                }
            }
        }
    }
    let text = mach
        .segment("__TEXT")
        .ok_or_else(|| bad(&format!("{id}: member has no __TEXT segment")))?;
    let mut mapped_size = 0u64;
    for segment in &mach.segments {
        if segment.name == "__LINKEDIT" {
            continue;
        }
        let end = segment
            .vmaddr
            .checked_add(segment.vmsize)
            .ok_or_else(|| bad(&format!("{id}: member segment address overflows")))?;
        if end > text.vmaddr {
            mapped_size = mapped_size.max(end - text.vmaddr);
        }
    }
    // An arm64 kext is split across the collection's regions; its executable
    // wrapper (`_PrelinkExecutableSize`) is the header's __TEXT.
    if cputype == CPU_TYPE_ARM64 {
        mapped_size = text.vmsize;
    }
    if mapped_size == 0 || mapped_size >= MAX_IMAGE_SIZE {
        return Err(bad(&format!("{id}: mapped image size is out of range")));
    }
    if is_kernel && entry.vmaddr != text.vmaddr {
        return Err(bad(
            "kernel fileset entry vmaddr is not the kernel __TEXT VA",
        ));
    }
    Ok(MemberInfo {
        vmaddr: text.vmaddr,
        mapped_size,
        mach,
    })
}

fn filetype_name(filetype: u32) -> &'static str {
    match filetype {
        MH_EXECUTE => "MH_EXECUTE",
        MH_KEXT_BUNDLE => "MH_KEXT_BUNDLE",
        MH_FILESET => "MH_FILESET",
        _ => "other",
    }
}

/// Walks the collection's chains as xnu does at slide 0 and returns the bytes
/// with every address in place, which is what the checks below read. A
/// collection without chains is returned as it is.
pub(crate) fn resolve_chains(bytes: &[u8]) -> Result<Vec<u8>, String> {
    let hdr_off = find_header(bytes)?;
    let top = MachFile::parse_at("collection", bytes.to_vec(), hdr_off)?;
    let mut resolved = bytes.to_vec();
    if top.linkedit_data.is_empty() {
        return Ok(resolved);
    }
    if top.linkedit_data.len() != 1 || top.linkedit_data[0].cmd != LC_DYLD_CHAINED_FIXUPS {
        return Err(bad(
            "collection header carries link-edit data other than one chain command",
        ));
    }
    let arm64 = top.cputype == CPU_TYPE_ARM64;
    if !arm64 && top.cputype != CPU_TYPE_X86_64 {
        return Err(bad(
            "chains are read for an x86_64 or arm64 collection only",
        ));
    }
    let linkedit = top
        .segment("__LINKEDIT")
        .ok_or_else(|| bad("collection has chains and no top-level __LINKEDIT"))?;
    let dataoff = u64::from(top.linkedit_data[0].dataoff);
    let datasize = u64::from(top.linkedit_data[0].datasize);
    if dataoff < linkedit.fileoff
        || dataoff + datasize > linkedit.fileoff + linkedit.filesize
        || dataoff + datasize > bytes.len() as u64
    {
        return Err(bad("the chain data lies outside the top-level __LINKEDIT"));
    }
    let mapped = || top.segments.iter().filter(|segment| segment.vmsize != 0);
    let target_base = mapped()
        .map(|segment| segment.vmaddr)
        .min()
        .ok_or_else(|| bad("collection has no mapped top-level segment"))?;
    let end_va = mapped()
        .map(|segment| segment.vmaddr.saturating_add(segment.vmsize))
        .max()
        .unwrap_or(0);
    // x86_64: the file is the image from the kernel's base, and xnu counts
    // from the lowest top-level segment. arm64: the header is the start of
    // the file and of the collection, and xnu counts from it.
    let frame = if arm64 {
        let text = top
            .segment("__TEXT")
            .ok_or_else(|| bad("collection has chains and no top-level __TEXT"))?;
        if hdr_off != 0 || text.fileoff != 0 || text.vmaddr != target_base {
            return Err(bad(
                "an arm64 collection with chains does not begin with its header",
            ));
        }
        crate::chain::Frame {
            header_va: text.vmaddr,
            file_va: text.vmaddr,
            target_base,
            end_va,
            page_size: crate::util::ARM64_PAGE_SIZE as u64,
            format: crate::chain::PTR_64_KERNEL_CACHE,
            segment_count: top.segments.len(),
        }
    } else {
        crate::chain::Frame {
            header_va: X86_KERNEL_BASE + hdr_off as u64,
            file_va: X86_KERNEL_BASE,
            target_base,
            end_va,
            page_size: PAGE_SIZE as u64,
            format: crate::chain::PTR_X86_64_KERNEL_CACHE,
            segment_count: top.segments.len(),
        }
    };
    let blob = &bytes[dataoff as usize..(dataoff + datasize) as usize];
    let sites = crate::chain::resolve(&mut resolved, &frame, blob)?;
    if arm64 {
        // xnu moves every address itself: a place may be in any segment but
        // the two that hold no code or data of a member.
        for site in sites {
            let inside = top.segments.iter().any(|segment| {
                segment.name != "__LINKEDIT"
                    && segment.name != "__PRELINK_INFO"
                    && site >= segment.vmaddr
                    && site + 8 <= segment.vmaddr + segment.vmsize
            });
            if !inside {
                return Err(bad(&format!(
                    "chained place 0x{site:x} lies in no segment that holds a member's bytes"
                )));
            }
        }
        return Ok(resolved);
    }
    // Only a kext's own bytes are chained: the kernel proper keeps its
    // relocation records, and nothing else in the collection holds an address.
    let kexts = top
        .segment("__PRELINK_TEXT")
        .ok_or_else(|| bad("collection has chains and no top-level __PRELINK_TEXT"))?;
    for site in sites {
        if site < kexts.vmaddr || site + 8 > kexts.vmaddr + kexts.vmsize {
            return Err(bad(&format!(
                "chained place 0x{site:x} lies outside the top-level __PRELINK_TEXT"
            )));
        }
    }
    Ok(resolved)
}

pub fn check_collection(bytes: &[u8]) -> Result<(), String> {
    let resolved = resolve_chains(bytes)?;
    let bytes = resolved.as_slice();
    let hdr_off = find_header(bytes)?;
    let top = MachFile::parse_at("collection", bytes.to_vec(), hdr_off)?;
    let arm64 = top.cputype == CPU_TYPE_ARM64;
    if !arm64 && top.cputype != CPU_TYPE_X86_64 {
        return Err(bad(&format!(
            "collection cputype 0x{:x} is neither x86_64 nor arm64",
            top.cputype
        )));
    }
    if top.filetype != MH_FILESET {
        return Err(bad("collection header is not MH_FILESET"));
    }
    if top.flags != 0 {
        return Err(bad("collection header flags are not zero"));
    }
    if !top.dyld_infos.is_empty() {
        return Err(bad("collection header carries dyld info commands"));
    }
    let text = top
        .segment("__TEXT")
        .ok_or_else(|| bad("collection has no top-level __TEXT"))?;
    // x86_64 places the collection after the kernel in a file that starts at
    // K_base; arm64 starts the file with the header, at the link address
    // (design-kernel-collection.md 2.7).
    let base = if arm64 {
        if hdr_off != 0 {
            return Err(bad("arm64 collection header is not at file offset 0"));
        }
        text.vmaddr
    } else {
        X86_KERNEL_BASE
    };
    let hdr_va = base
        .checked_add(hdr_off as u64)
        .ok_or_else(|| bad("collection header VA overflows"))?;
    if text.vmaddr != hdr_va {
        return Err(bad(&format!(
            "top-level __TEXT.vmaddr 0x{:x} != header VA 0x{hdr_va:x}",
            text.vmaddr
        )));
    }
    if text.maxprot != VM_PROT_READ || text.initprot != VM_PROT_READ {
        return Err(bad("top-level __TEXT protections are not r--/r--"));
    }
    if !text.sections.is_empty() {
        return Err(bad("top-level __TEXT has unexpected sections"));
    }
    for segment in &top.segments {
        check_segment_mapping("collection", segment, base, bytes.len())?;
    }
    let prelink_text = top
        .segment("__PRELINK_TEXT")
        .ok_or_else(|| bad("collection has no top-level __PRELINK_TEXT"))?;
    if arm64 {
        // arm64 kext text runs from the top-level __TEXT_EXEC; __PRELINK_TEXT
        // holds the kexts' headers and read-only __TEXT.
        if prelink_text.maxprot != VM_PROT_READ | VM_PROT_WRITE
            || prelink_text.initprot != VM_PROT_READ
        {
            return Err(bad("top-level __PRELINK_TEXT protections are not rw-/r--"));
        }
    } else if prelink_text.maxprot != VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE
        || prelink_text.initprot != VM_PROT_READ | VM_PROT_EXECUTE
    {
        return Err(bad("top-level __PRELINK_TEXT protections are not rwx/r-x"));
    }
    let linkedit = top
        .segment("__LINKEDIT")
        .ok_or_else(|| bad("collection has no top-level __LINKEDIT"))?;
    if linkedit.maxprot != VM_PROT_READ || linkedit.initprot != VM_PROT_READ {
        return Err(bad("top-level __LINKEDIT protections are not r--/r--"));
    }
    if linkedit.filesize < PAGE_SIZE as u64
        || linkedit.filesize % PAGE_SIZE as u64 != 0
        || linkedit.vmsize % PAGE_SIZE as u64 != 0
    {
        return Err(bad(
            "top-level __LINKEDIT is not page-aligned and non-empty",
        ));
    }

    if top.filesets.is_empty() {
        return Err(bad("collection has no LC_FILESET_ENTRY commands"));
    }
    if top.filesets[0].entry_id != "com.apple.kernel" {
        return Err(bad("first fileset entry is not com.apple.kernel"));
    }
    let kernel_entries = top
        .filesets
        .iter()
        .filter(|entry| entry.entry_id == "com.apple.kernel")
        .count();
    if kernel_entries != 1 {
        return Err(bad(
            "collection must have exactly one com.apple.kernel entry",
        ));
    }
    let mut seen_ids = BTreeSet::new();
    for entry in &top.filesets {
        if !seen_ids.insert(entry.entry_id.clone()) {
            return Err(bad(&format!(
                "duplicate fileset entry id {}",
                entry.entry_id
            )));
        }
    }

    let mut members: BTreeMap<String, MemberInfo> = BTreeMap::new();
    let mut kext_end = 0u64;
    for entry in &top.filesets {
        let is_kernel = entry.entry_id == "com.apple.kernel";
        let member = check_member(&entry.entry_id, entry, bytes, base, top.cputype, is_kernel)?;
        // On arm64 the kernel's symbols ride in the top-level __LINKEDIT, as
        // in Apple's collections; keepsyms keeps them (OSKext.cpp:1382-1386).
        if is_kernel {
            if let Some(kernel_linkedit) = member.mach.segment("__LINKEDIT").filter(|_| !arm64) {
                if ranges_overlap(
                    kernel_linkedit.vmaddr,
                    kernel_linkedit.vmsize,
                    linkedit.vmaddr,
                    linkedit.vmsize,
                ) {
                    return Err(bad(
                        "top-level __LINKEDIT overlaps the kernel member's __LINKEDIT",
                    ));
                }
            }
        } else {
            for segment in &member.mach.segments {
                if segment.name != "__LINKEDIT" {
                    kext_end = kext_end.max(segment.vmaddr + segment.vmsize);
                }
            }
        }
        for segment in &member.mach.segments {
            if !is_kernel
                && segment.name != "__LINKEDIT"
                && ranges_overlap(
                    segment.vmaddr,
                    segment.vmsize,
                    linkedit.vmaddr,
                    linkedit.vmsize,
                )
            {
                return Err(bad(&format!(
                    "top-level __LINKEDIT overlaps member {} segment {}",
                    entry.entry_id, segment.name
                )));
            }
        }
        members.insert(entry.entry_id.clone(), member);
    }
    let mut segment_list: Vec<(&str, &Segment)> = Vec::new();
    for segment in &top.segments {
        segment_list.push((COLLECTION, segment));
    }
    for (id, member) in &members {
        for segment in &member.mach.segments {
            segment_list.push((id.as_str(), segment));
        }
    }
    check_segment_overlaps(&segment_list)?;

    let mut top_nonlinkedit_end = 0u64;
    for segment in &top.segments {
        if segment.name != "__LINKEDIT" {
            top_nonlinkedit_end = top_nonlinkedit_end.max(segment.vmaddr + segment.vmsize);
        }
    }
    if top_nonlinkedit_end < kext_end {
        return Err(bad(&format!(
            "top-level non-LINKEDIT segments end at 0x{top_nonlinkedit_end:x}, before the last kext byte 0x{kext_end:x} (C9)"
        )));
    }

    check_prelink_info(&top, bytes, base, &members)?;
    if arm64 {
        check_arm64_layout(&top, &members)?;
    }
    Ok(())
}

fn top_range(top: &MachFile, name: &str) -> Result<(u64, u64), String> {
    let segment = top
        .segment(name)
        .ok_or_else(|| bad(&format!("arm64 collection has no top-level {name}")))?;
    Ok((segment.vmaddr, segment.vmaddr + segment.vmsize))
}

fn kernel_segment<'a>(kernel: &'a MachFile, name: &str) -> Result<&'a Segment, String> {
    kernel
        .segment(name)
        .ok_or_else(|| bad(&format!("arm64 kernel member has no {name}")))
}

/// arm_vm_init's fileset rules (osfmk/arm64/arm_vm_init.c:2025-2075), which
/// are assert()s and so only checked at boot on a DEVELOPMENT kernel, and the
/// kext placement they imply (design-kernel-collection.md 2.7).
fn check_arm64_layout(
    top: &MachFile,
    members: &BTreeMap<String, MemberInfo>,
) -> Result<(), String> {
    let kernel = &members
        .get("com.apple.kernel")
        .ok_or_else(|| bad("collection has no com.apple.kernel member"))?
        .mach;
    let (hdr_va, _) = top_range(top, "__TEXT")?;
    if kernel_segment(kernel, "__TEXT")?.vmaddr == hdr_va {
        return Err(bad(
            "arm64 kernel __TEXT sits at the collection header VA; it must move (arm_init.c:252)",
        ));
    }
    for name in [
        "__PLK_TEXT_EXEC",
        "__PLK_DATA_CONST",
        "__PRELINK_DATA",
        "__PRELINK_TEXT",
        "__PRELINK_INFO",
    ] {
        let segment = kernel_segment(kernel, name)?;
        if segment.vmaddr == 0 || segment.vmsize != 0 {
            return Err(bad(&format!(
                "arm64 kernel {name} must be empty with an address (arm_vm_init.c:2030-2072)"
            )));
        }
    }
    let last = kernel_segment(kernel, "__LAST")?;
    let text_exec = kernel_segment(kernel, "__TEXT_EXEC")?;
    let (tx, tx_end) = top_range(top, "__TEXT_EXEC")?;
    if tx != text_exec.vmaddr {
        return Err(bad(
            "top-level __TEXT_EXEC does not start at the kernel's __TEXT_EXEC",
        ));
    }
    if last.vmaddr < tx || last.vmaddr + last.vmsize > tx_end {
        return Err(bad(
            "top-level __TEXT_EXEC does not contain the kernel's __LAST",
        ));
    }
    let plk_text = (last.vmaddr + last.vmsize, tx_end);
    let lastdc = kernel_segment(kernel, "__LASTDATA_CONST")?;
    if lastdc.vmsize == 0 {
        return Err(bad("arm64 kernel __LASTDATA_CONST is empty"));
    }
    let (dc, dc_end) = top_range(top, "__DATA_CONST")?;
    if lastdc.vmaddr < dc || lastdc.vmaddr + lastdc.vmsize > dc_end {
        return Err(bad(
            "top-level __DATA_CONST does not contain the kernel's __LASTDATA_CONST",
        ));
    }
    let plk_dc = (lastdc.vmaddr + lastdc.vmsize, dc_end);
    let prelink_data = kernel_segment(kernel, "__PRELINK_DATA")?;
    let (data, data_end) = top_range(top, "__DATA")?;
    if prelink_data.vmaddr < data || prelink_data.vmaddr > data_end {
        return Err(bad(
            "top-level __DATA does not contain the kernel's __PRELINK_DATA",
        ));
    }
    let plk_data = (prelink_data.vmaddr, data_end);
    if plk_text.1 <= plk_text.0 || plk_dc.1 <= plk_dc.0 {
        return Err(bad(
            "kext __TEXT_EXEC and __DATA_CONST ranges must both be non-empty (arm_vm_init.c:2081)",
        ));
    }
    let ptext = top_range(top, "__PRELINK_TEXT")?;
    let linkedit = top_range(top, "__LINKEDIT")?;
    for (id, member) in members {
        if id == "com.apple.kernel" {
            continue;
        }
        for segment in &member.mach.segments {
            let range = match segment.name.as_str() {
                "__TEXT" => ptext,
                "__TEXT_EXEC" => plk_text,
                "__DATA_CONST" => plk_dc,
                "__DATA" => plk_data,
                "__LINKEDIT" => linkedit,
                other => {
                    return Err(bad(&format!(
                        "{id}: arm64 kext segment {other} has no collection range"
                    )))
                }
            };
            if segment.vmaddr < range.0 || segment.vmaddr + segment.vmsize > range.1 {
                return Err(bad(&format!(
                    "{id}: segment {} at 0x{:x} lies outside its collection range 0x{:x}-0x{:x}",
                    segment.name, segment.vmaddr, range.0, range.1
                )));
            }
        }
    }
    Ok(())
}

fn ranges_overlap(a_start: u64, a_size: u64, b_start: u64, b_size: u64) -> bool {
    a_start < b_start.saturating_add(b_size) && b_start < a_start.saturating_add(a_size)
}
