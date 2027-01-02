// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `kernelcache` (ADR-84, S09, WP1.10): pack a kernel and its kexts into one
//! `MH_FILESET` collection, the boot collection the loader looks through for the
//! entry id `com.apple.kernel` (Boot/loader/macho.c).
//!
//! Two things make the result bootable by that loader. The members are appended
//! page-aligned and each `fileset_entry_command` records where. And every
//! member's segments are relocated: a member keeps the file offsets it was
//! linked with, but the loader reads a segment's `fileoff` against the whole
//! collection, so each is rewritten to its place in the file. Apple's own
//! collections do the same through fixups; a static kernel needs none.

use std::path::{Path, PathBuf};

mod chain;
mod check;
mod collection;
mod macho;
mod plist;
mod sha256;
mod split;
mod util;
mod version;
mod vtable;

#[cfg(test)]
mod testkit;

const MH_MAGIC_64: u32 = 0xfeed_facf;
const MH_EXECUTE: u32 = 2;
const MH_BUNDLE: u32 = 8;
const MH_KEXT_BUNDLE: u32 = 0xb;
const MH_FILESET: u32 = 0xc;
const LC_SEGMENT_64: u32 = 0x19;
const LC_FILESET_ENTRY: u32 = 0x8000_0035;

/// Members start on a 16 KiB boundary, which every supported page size divides.
const MEMBER_ALIGN: usize = 0x4000;

const KERNEL_ID: &str = "com.apple.kernel";

fn fail(what: &str) -> String {
    format!("error: E-KERNELCACHE: {what}")
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if let Err(message) = run(&args) {
        eprintln!("{message}");
        std::process::exit(1);
    }
}

fn run(args: &[String]) -> Result<(), String> {
    if args.iter().any(|arg| {
        matches!(
            arg.as_str(),
            "--kernel"
                | "--check-only"
                | "--pseudo"
                | "--arch"
                | "--map"
                | "--unsafe-omit-linkedit"
        )
    }) {
        return run_collection(args);
    }
    let mut output: Option<String> = None;
    let mut files: Vec<String> = Vec::new();
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.as_str() {
            "-o" | "--output" => match rest.next() {
                Some(path) => output = Some(path.clone()),
                None => return Err(fail("-o needs a path")),
            },
            other if other.starts_with('-') => {
                return Err(format!("error: E-USAGE: unknown switch {other}"));
            }
            other => files.push(other.to_string()),
        }
    }
    if files.is_empty() {
        return Err(String::from(
            "error: E-USAGE: kernelcache -o <out> <kernel> [kext...]",
        ));
    }
    let out_path = output.ok_or_else(|| fail("no output: kernelcache -o <out> ..."))?;

    let mut members: Vec<Member> = Vec::new();
    for (index, file) in files.iter().enumerate() {
        let path = Path::new(file);
        let bytes = std::fs::read(path).map_err(|e| fail(&format!("{file}: {e}")))?;
        let id = if index == 0 {
            KERNEL_ID.to_string()
        } else {
            path.file_stem()
                .map(|s| s.to_string_lossy().into_owned())
                .ok_or_else(|| fail(&format!("{file}: no name for a kext id")))?
        };
        members.push(Member::read(&id, bytes)?);
    }

    let image = pack(&members)?;
    std::fs::write(&out_path, &image).map_err(|e| fail(&format!("{out_path}: {e}")))?;
    println!(
        "kernelcache: {out_path}: {} member(s), {} bytes; {KERNEL_ID} at 0x{:x}",
        members.len(),
        image.len(),
        round_up(
            32 + members.iter().map(|m| entry_size(&m.id)).sum::<usize>(),
            MEMBER_ALIGN
        )
    );
    Ok(())
}

fn run_collection(args: &[String]) -> Result<(), String> {
    let mut output: Option<PathBuf> = None;
    let mut kernel: Option<PathBuf> = None;
    let mut pseudo: Option<PathBuf> = None;
    let mut map_path: Option<PathBuf> = None;
    let mut arch = String::from("x86_64");
    let mut check_only = false;
    let mut unsafe_omit_linkedit = false;
    let mut kexts: Vec<PathBuf> = Vec::new();
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.as_str() {
            "-o" | "--output" => match rest.next() {
                Some(path) => output = Some(PathBuf::from(path)),
                None => return Err(fail("-o needs a path")),
            },
            "--kernel" => match rest.next() {
                Some(path) => kernel = Some(PathBuf::from(path)),
                None => return Err(fail("--kernel needs a path")),
            },
            "--pseudo" => match rest.next() {
                Some(path) => pseudo = Some(PathBuf::from(path)),
                None => return Err(fail("--pseudo needs a directory")),
            },
            "--map" => match rest.next() {
                Some(path) => map_path = Some(PathBuf::from(path)),
                None => return Err(fail("--map needs a path")),
            },
            "--arch" => match rest.next() {
                Some(value) => arch = value.clone(),
                None => return Err(fail("--arch needs x86_64 or arm64")),
            },
            "--check-only" => check_only = true,
            "--unsafe-omit-linkedit" => {
                if cfg!(feature = "negative-fixtures") {
                    unsafe_omit_linkedit = true;
                } else {
                    return Err(String::from(
                        "error: E-USAGE: --unsafe-omit-linkedit needs the negative-fixtures feature",
                    ));
                }
            }
            other if other.starts_with('-') => {
                return Err(format!("error: E-USAGE: unknown switch {other}"));
            }
            other => {
                kexts.push(PathBuf::from(other));
            }
        }
    }
    if check_only {
        if kexts.len() != 1 || kernel.is_some() || output.is_some() {
            return Err(String::from(
                "error: E-USAGE: kernelcache --check-only <collection>",
            ));
        }
        let path = &kexts[0];
        let bytes =
            std::fs::read(path).map_err(|error| fail(&format!("{}: {error}", path.display())))?;
        check::check_collection(&bytes)?;
        println!("kernelcache: {}: OK", path.display());
        return Ok(());
    }
    let kernel = kernel.ok_or_else(|| {
        String::from(
            "error: E-USAGE: kernelcache -o <out> --kernel <kernel-macho> [--pseudo <dir>] [kext...]",
        )
    })?;
    let out_path = output.ok_or_else(|| fail("no output: kernelcache -o <out> ..."))?;
    let result = collection::build(&collection::BuildOptions {
        kernel,
        pseudo,
        kexts,
        arch,
        unsafe_omit_linkedit,
    })?;
    std::fs::write(&out_path, &result.bytes)
        .map_err(|error| fail(&format!("{}: {error}", out_path.display())))?;
    if let Some(map_path) = map_path {
        std::fs::write(&map_path, &result.map)
            .map_err(|error| fail(&format!("{}: {error}", map_path.display())))?;
    }
    println!("kernelcache: {}: {}", out_path.display(), result.summary);
    Ok(())
}

struct Member {
    id: String,
    cputype: u32,
    /// First segment's vmaddr, recorded in the entry; 0 when it has none.
    vmaddr: u64,
    bytes: Vec<u8>,
    /// Where the member lands in the collection; filled in by `pack`.
    offset: usize,
}

impl Member {
    fn read(id: &str, bytes: Vec<u8>) -> Result<Member, String> {
        if bytes.len() < 32 {
            return Err(fail(&format!("{id}: shorter than a Mach-O header")));
        }
        if rd32(&bytes, 0) != MH_MAGIC_64 {
            return Err(fail(&format!("{id}: not a 64-bit little-endian Mach-O")));
        }
        let filetype = rd32(&bytes, 12);
        if filetype == MH_FILESET {
            return Err(fail(&format!(
                "{id}: is itself a collection; nesting is refused"
            )));
        }
        if filetype != MH_EXECUTE && filetype != MH_BUNDLE && filetype != MH_KEXT_BUNDLE {
            return Err(fail(&format!(
                "{id}: filetype {filetype} is not an MH_EXECUTE, MH_BUNDLE or MH_KEXT_BUNDLE"
            )));
        }
        let mut member = Member {
            id: id.to_string(),
            cputype: rd32(&bytes, 4),
            vmaddr: 0,
            bytes,
            offset: 0,
        };
        member.check_commands()?;
        Ok(member)
    }

    /// Walks the load commands once: they must be readable, and the first
    /// segment's vmaddr is what the entry records.
    fn check_commands(&mut self) -> Result<(), String> {
        let (ncmds, end) = self.commands()?;
        let mut at = 32usize;
        for _ in 0..ncmds {
            if at + 8 > end {
                return Err(fail(&format!(
                    "{}: a load command overruns sizeofcmds",
                    self.id
                )));
            }
            let cmd = rd32(&self.bytes, at);
            let size = rd32(&self.bytes, at + 4) as usize;
            if size < 8 || at + size > end {
                return Err(fail(&format!(
                    "{}: a load command has a bad cmdsize",
                    self.id
                )));
            }
            if cmd == LC_SEGMENT_64 && size >= 72 && self.vmaddr == 0 {
                self.vmaddr = rd64(&self.bytes, at + 24);
            }
            at += size;
        }
        Ok(())
    }

    fn commands(&self) -> Result<(usize, usize), String> {
        let ncmds = rd32(&self.bytes, 16) as usize;
        let sizeofcmds = rd32(&self.bytes, 20) as usize;
        let end = 32usize
            .checked_add(sizeofcmds)
            .filter(|end| *end <= self.bytes.len())
            .ok_or_else(|| fail(&format!("{}: load commands run past the file", self.id)))?;
        if ncmds == 0 || sizeofcmds == 0 {
            return Err(fail(&format!("{}: has no load commands", self.id)));
        }
        Ok((ncmds, end))
    }

    /// Adds the member's place in the collection to every segment's file offsets,
    /// so the loader, which reads them against the whole file, finds the bytes.
    fn relocate(&mut self) -> Result<(), String> {
        let (ncmds, _) = self.commands()?;
        let base = self.offset as u32;
        let mut at = 32usize;
        for _ in 0..ncmds {
            let cmd = rd32(&self.bytes, at);
            let size = rd32(&self.bytes, at + 4) as usize;
            if cmd == LC_SEGMENT_64 && size >= 72 {
                if rd64(&self.bytes, at + 48) > 0 {
                    let fileoff = rd64(&self.bytes, at + 40);
                    put_u64(&mut self.bytes, at + 40, fileoff + self.offset as u64);
                }
                let nsects = rd32(&self.bytes, at + 64) as usize;
                if 72 + nsects * 80 <= size {
                    for section in 0..nsects {
                        let field = at + 72 + section * 80 + 48;
                        let offset = rd32(&self.bytes, field);
                        if offset != 0 {
                            put_u32(&mut self.bytes, field, offset + base);
                        }
                    }
                }
            }
            at += size;
        }
        Ok(())
    }
}

fn pack(members: &[Member]) -> Result<Vec<u8>, String> {
    if members.is_empty() {
        return Err(fail("a collection needs at least one member"));
    }
    if members.iter().any(|m| m.cputype != members[0].cputype) {
        return Err(fail("members disagree on the cputype"));
    }
    let sizeofcmds: usize = members.iter().map(|m| entry_size(&m.id)).sum();
    let mut cursor = round_up(32 + sizeofcmds, MEMBER_ALIGN);

    let mut placed: Vec<Member> = Vec::with_capacity(members.len());
    for member in members {
        let mut copy = Member {
            id: member.id.clone(),
            cputype: member.cputype,
            vmaddr: member.vmaddr,
            bytes: member.bytes.clone(),
            offset: cursor,
        };
        copy.relocate()?;
        cursor = round_up(cursor + copy.bytes.len(), MEMBER_ALIGN);
        placed.push(copy);
    }

    let mut out = vec![0u8; cursor];
    put_u32(&mut out, 0, MH_MAGIC_64);
    put_u32(&mut out, 4, placed[0].cputype);
    put_u32(&mut out, 8, rd32(&placed[0].bytes, 8));
    put_u32(&mut out, 12, MH_FILESET);
    put_u32(&mut out, 16, placed.len() as u32);
    put_u32(&mut out, 20, sizeofcmds as u32);

    let mut at = 32usize;
    for member in &placed {
        let size = entry_size(&member.id);
        put_u32(&mut out, at, LC_FILESET_ENTRY);
        put_u32(&mut out, at + 4, size as u32);
        put_u64(&mut out, at + 8, member.vmaddr);
        put_u64(&mut out, at + 16, member.offset as u64);
        put_u32(&mut out, at + 24, 32);
        put_u32(&mut out, at + 28, 0);
        out[at + 32..at + 32 + member.id.len()].copy_from_slice(member.id.as_bytes());
        at += size;
    }
    for member in &placed {
        let end = member.offset + member.bytes.len();
        out[member.offset..end].copy_from_slice(&member.bytes);
    }
    Ok(out)
}

/// fileset_entry_command plus the id and its NUL, padded to 8 bytes.
fn entry_size(id: &str) -> usize {
    round_up(32 + id.len() + 1, 8)
}

fn round_up(value: usize, unit: usize) -> usize {
    (value + unit - 1) & !(unit - 1)
}

fn rd32(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

fn rd64(data: &[u8], at: usize) -> u64 {
    let mut bytes = [0u8; 8];
    bytes.copy_from_slice(&data[at..at + 8]);
    u64::from_le_bytes(bytes)
}

fn put_u32(data: &mut [u8], at: usize, value: u32) {
    data[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

fn put_u64(data: &mut [u8], at: usize, value: u64) {
    data[at..at + 8].copy_from_slice(&value.to_le_bytes());
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A minimal member: one __TEXT segment holding `payload` at file offset
    /// 0x1000, which is the shape a linked member has.
    fn member(filetype: u32, payload: u8) -> Vec<u8> {
        let mut image = vec![0u8; 0x1100];
        put_u32(&mut image, 0, MH_MAGIC_64);
        put_u32(&mut image, 4, 0x0100_0007);
        put_u32(&mut image, 8, 3);
        put_u32(&mut image, 12, filetype);
        put_u32(&mut image, 16, 1);
        put_u32(&mut image, 20, 72);
        put_u32(&mut image, 32, LC_SEGMENT_64);
        put_u32(&mut image, 36, 72);
        image[40..46].copy_from_slice(b"__TEXT");
        put_u64(&mut image, 56, 0xffff_ff80_0020_0000);
        put_u64(&mut image, 64, 0x100);
        put_u64(&mut image, 72, 0x1000);
        put_u64(&mut image, 80, 0x100);
        for byte in &mut image[0x1000..] {
            *byte = payload;
        }
        image
    }

    #[test]
    fn packs_a_kernel_and_a_kext() {
        let kernel = Member::read(KERNEL_ID, member(MH_EXECUTE, 0x11)).unwrap();
        let kext = Member::read("apple.hfs.kext", member(MH_BUNDLE, 0x22)).unwrap();
        let out = pack(&[kernel, kext]).unwrap();

        assert_eq!(rd32(&out, 0), MH_MAGIC_64);
        assert_eq!(rd32(&out, 12), MH_FILESET);
        assert_eq!(rd32(&out, 16), 2);
        assert_eq!(
            rd32(&out, 20) as usize,
            entry_size(KERNEL_ID) + entry_size("apple.hfs.kext")
        );

        // First entry: id, then the member at its 16 KiB boundary.
        let id_at = 32 + rd32(&out, 32 + 24) as usize;
        assert_eq!(&out[id_at..id_at + KERNEL_ID.len()], KERNEL_ID.as_bytes());
        let first = rd64(&out, 48) as usize;
        assert_eq!(first % MEMBER_ALIGN, 0);
        // The member arrives whole, header first, at that offset.
        assert_eq!(rd32(&out, first), MH_MAGIC_64);
        assert_eq!(&out[first + 40..first + 46], b"__TEXT");
        // The segment's file offset now points into the collection.
        let fileoff = rd64(&out, first + 72) as usize;
        assert_eq!(fileoff, first + 0x1000);
        assert_eq!(out[fileoff], 0x11);

        // Second entry: the kext's segment points into the collection too, not
        // at its own bundle's offset.
        let second = 32 + entry_size(KERNEL_ID);
        assert_eq!(rd32(&out, second), LC_FILESET_ENTRY);
        let kext = rd64(&out, second + 16) as usize;
        assert_eq!(kext % MEMBER_ALIGN, 0);
        assert_eq!(rd32(&out, kext + 12), MH_BUNDLE);
        let kext_fileoff = rd64(&out, kext + 72) as usize;
        assert_eq!(kext_fileoff, kext + 0x1000);
        assert_eq!(out[kext_fileoff], 0x22);
    }

    #[test]
    fn takes_a_bundle_and_a_kext_bundle_but_not_a_dylib() {
        assert!(Member::read("bundle", member(MH_BUNDLE, 0)).is_ok());
        assert!(Member::read("kext", member(MH_KEXT_BUNDLE, 0)).is_ok());
        // MH_DYLIB is 6; a dylib is not a fileset member.
        assert!(Member::read("dylib", member(6, 0)).is_err());
    }

    #[test]
    fn refuses_an_elf_a_nested_collection_and_a_mixed_cpu() {
        assert!(Member::read("elf", vec![0x7fu8; 64]).is_err());
        assert!(Member::read("nested", member(MH_FILESET, 0)).is_err());
        let kernel = Member::read(KERNEL_ID, member(MH_EXECUTE, 0)).unwrap();
        let mut arm = member(MH_BUNDLE, 0);
        put_u32(&mut arm, 4, 0x0100_000c);
        let kext = Member::read("arm.kext", arm).unwrap();
        assert!(pack(&[kernel, kext]).is_err());
    }
}
