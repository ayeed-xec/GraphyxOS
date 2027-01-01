// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge codesign`, the ad-hoc signer (S12, WP1.11): an embedded `LC_CODE_SIGNATURE`
//! holding a `SuperBlob` whose `CodeDirectory` is SHA-256 pages of the file, with
//! the ad-hoc flag set. `--verify` recomputes the page hashes and refuses a
//! tampered file. The kernel's trust-cache check reads the same structure
//! (`TrustCache/API.h`), so the tool writes the format it will be checked in.
//! `--cdhash` prints a signed file's cdhash, the first 20 bytes of the SHA-256
//! of its `CodeDirectory`, which is what a trust cache entry names (ADR-165).
//!
//! The page forge signs with is the target's: 4 KiB for x86_64 and 16 KiB
//! otherwise. `--verify` and `--cdhash` read what xnu accepts, its own
//! `PAGE_SHIFT` or 4 KiB (`bsd/kern/ubc_subr.c`, `cs_validate_codedirectory`):
//! 4 KiB pages for either CPU, as other linkers write them, and 16 KiB pages
//! for a CPU whose page that is. x86_64's `PAGE_SHIFT` is 12.
//!
//! Only thin, little-endian 64-bit Mach-O images are signed: nothing in the tree
//! produces a universal file, and a big-endian image is not a target output.

use std::path::Path;

const MH_MAGIC_64: u32 = 0xfeed_facf;
const LC_SEGMENT_64: u32 = 0x19;
const LC_CODE_SIGNATURE: u32 = 0x1d;
const CSMAGIC_EMBEDDED_SIGNATURE: u32 = 0xfade_0cc0;
const CSMAGIC_CODEDIRECTORY: u32 = 0xfade_0c02;
const CSMAGIC_EMBEDDED_ENTITLEMENTS: u32 = 0xfade_7171;
const CSSLOT_CODEDIRECTORY: u32 = 0;
const CSSLOT_ENTITLEMENTS: u32 = 5;
const CS_ADHOC: u32 = 0x2;
/// Library validation: the process maps only code with an accepted signature.
const CS_REQUIRE_LV: u32 = 0x2000;
/// The hardened runtime (`osfmk/kern/cs_blobs.h`).
const CS_RUNTIME: u32 = 0x1_0000;
const CS_EXECSEG_MAIN_BINARY: u64 = 0x1;
const MH_EXECUTE: u32 = 2;
const CD_VERSION: u32 = 0x20100;
/// The first version with the `runtime` field (`CS_SUPPORTSRUNTIME`): a code
/// directory with `CS_RUNTIME` is written in it, as codesign(1) does.
const CD_VERSION_RUNTIME: u32 = 0x20500;
/// `CodeDirectory` v=0x20500: the 48 bytes below, then `teamOffset`, `spare3`,
/// `codeLimit64`, the three `execSeg` fields, `runtime` and
/// `preEncryptOffset`.
const CD_HEADER_RUNTIME: usize = 96;
/// The `runtime` field: the hardened runtime version signed for, 10.14.0
/// encoded as codesign(1) does (major << 16 | minor << 8 | patch).
const RUNTIME_VERSION: u32 = 0x000a_0e00;
/// `CodeDirectory` v=0x20100 is 48 bytes: the 44 of v=0x20001 and
/// `scatterOffset`, left zero (`osfmk/kern/cs_blobs.h`). xnu reads that field
/// for every v>=0x20100 directory, so a 44-byte header put the identifier's
/// first bytes there and `cs_validate_codedirectory` refused the signature.
const CD_HEADER: usize = 48;
const HASH_SIZE: usize = 32;
const CPU_TYPE_X86_64: u32 = 0x0100_0007;
/// Bytes of a cdhash: a trust cache entry's key.
const CDHASH_SIZE: usize = 20;
/// The empty info, requirements and resource slots: -1, -2 and -3.
const N_SPECIAL_SLOTS: usize = 3;

pub fn run(args: &[String]) -> Result<(), String> {
    let mut verify = false;
    let mut cdhash = false;
    let mut identifier: Option<String> = None;
    let mut entitlements: Option<String> = None;
    let mut options = Options::default();
    let mut files: Vec<String> = Vec::new();
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.as_str() {
            "--verify" => verify = true,
            "--cdhash" => cdhash = true,
            "--identifier" => match rest.next() {
                Some(id) => identifier = Some(id.clone()),
                None => return Err(String::from("error: E-USAGE: --identifier needs a value")),
            },
            "--entitlements" => match rest.next() {
                Some(path) => entitlements = Some(path.clone()),
                None => return Err(String::from("error: E-USAGE: --entitlements needs a file")),
            },
            "--runtime" => options.runtime = true,
            "--library-validation" => options.library_validation = true,
            "--pagesize" => {
                options.page_shift = match rest.next().map(String::as_str) {
                    Some("4096") => Some(12),
                    Some("16384") => Some(14),
                    _ => {
                        return Err(String::from(
                            "error: E-USAGE: --pagesize needs 4096 or 16384",
                        ));
                    }
                }
            }
            other if other.starts_with('-') => {
                return Err(format!("error: E-USAGE: unknown switch {other}"));
            }
            other => files.push(other.to_string()),
        }
    }
    if files.is_empty() {
        return Err(String::from(
            "error: E-USAGE: forge codesign [--verify | --cdhash] [--identifier <id>] [--entitlements <file>] [--runtime] [--library-validation] [--pagesize <bytes>] <mach-o>...",
        ));
    }
    if (verify || cdhash)
        && (identifier.is_some() || entitlements.is_some() || options != Options::default())
    {
        return Err(String::from(
            "error: E-USAGE: --identifier, --entitlements, --runtime, --library-validation and --pagesize sign; --verify and --cdhash do not read them",
        ));
    }
    let ent_bytes = match &entitlements {
        Some(file) => Some(std::fs::read(file).map_err(|e| fail(&format!("{file}: {e}")))?),
        None => None,
    };
    if verify && cdhash {
        return Err(String::from(
            "error: E-USAGE: --cdhash verifies too; give one of --verify and --cdhash",
        ));
    }
    for file in &files {
        let path = Path::new(file);
        if cdhash {
            println!("{}", cdhash_of(path)?);
        } else if verify {
            let info = verify_file(path)?;
            println!("codesign ok: {file}: {info}");
        } else {
            let info = sign(path, identifier.as_deref(), ent_bytes.as_deref(), options)?;
            println!("codesign: {file}: {info}");
        }
    }
    Ok(())
}

/// Signs the file and returns the hash of its code directory, which is what a
/// trust cache lists.
pub fn sign_and_hash(path: &Path, identifier: &str) -> Result<String, String> {
    sign_and_hash_entitled(path, identifier, None)
}

/// Signs the file with an entitlements plist, which the code directory covers
/// in special slot -5, and returns the hash of that code directory.
pub fn sign_and_hash_entitled(
    path: &Path,
    identifier: &str,
    entitlements: Option<&[u8]>,
) -> Result<String, String> {
    sign_and_hash_with(path, identifier, entitlements, Options::default())
}

/// The same with the code directory flags the program asks the policy for.
pub fn sign_and_hash_with(
    path: &Path,
    identifier: &str,
    entitlements: Option<&[u8]>,
    options: Options,
) -> Result<String, String> {
    sign(path, Some(identifier), entitlements, options)?;
    cdhash_of(path)
}

/// The hash of the code directory of a file whose pages match it.
fn cdhash_of(path: &Path) -> Result<String, String> {
    verify_file(path)?;
    let data = std::fs::read(path).map_err(|e| fail(&format!("{}: {e}", path.display())))?;
    Ok(hex(&read_signature(&data)?.cdhash))
}

/// The hash of the code directory a thin image carries, when its pages match
/// it; `None` for one with no `LC_CODE_SIGNATURE`.
pub fn carried_cdhash(data: &[u8]) -> Result<Option<String>, String> {
    if layout(data)?.codesig.is_none() {
        return Ok(None);
    }
    verify(data)?;
    Ok(Some(hex(&read_signature(data)?.cdhash)))
}

/// A signed image with no load commands but its signature, for tests elsewhere.
#[cfg(test)]
pub fn signed_image(cpu: u32, size: usize) -> Vec<u8> {
    let mut data = vec![0x5au8; size];
    data[..32].fill(0);
    put_u32(&mut data, 0, MH_MAGIC_64);
    put_u32(&mut data, 4, cpu);
    let l = layout(&data).unwrap();
    let shift = page_shift(&data);
    signed(
        data,
        &l,
        "org.graphyx.made",
        None,
        Options::default(),
        shift,
    )
    .unwrap()
    .0
}

/// The code page of the image's CPU, as a shift (see the module comment).
fn page_shift(data: &[u8]) -> u8 {
    if data.len() >= 8 && get_u32(data, 4) == CPU_TYPE_X86_64 {
        12
    } else {
        14
    }
}

/// Whether a code directory with pages of `signed` is read for a CPU whose page
/// is `cpu`: the kernel's rule (see the module comment).
fn page_shift_accepted(signed: u8, cpu: u8) -> bool {
    signed == 12 || signed == cpu
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// What the signer is asked to write into the code directory's flags beyond
/// ad hoc. The kernel's policy decides what a signature runs with
/// (`Kernel/Extensions/Image4`, ADR-790); these are the two flags it takes
/// from the signer.
#[derive(Clone, Copy, Default, PartialEq, Eq, Debug)]
pub struct Options {
    /// `CS_RUNTIME`: the hardened runtime, in a v=0x20500 code directory.
    pub runtime: bool,
    /// `CS_REQUIRE_LV`: library validation.
    pub library_validation: bool,
    /// The page the hashes cover, as a shift, when it is not the CPU's own:
    /// codesign(1)'s `--pagesize`.
    pub page_shift: Option<u8>,
}

impl Options {
    fn flags(self) -> u32 {
        let mut flags = CS_ADHOC;
        if self.runtime {
            flags |= CS_RUNTIME;
        }
        if self.library_validation {
            flags |= CS_REQUIRE_LV;
        }
        flags
    }

    fn header(self) -> usize {
        if self.runtime {
            CD_HEADER_RUNTIME
        } else {
            CD_HEADER
        }
    }
}

/// The executable segment a v=0x20400 or later code directory names.
#[derive(Clone, Copy, Default)]
struct ExecSegment {
    base: u64,
    limit: u64,
    flags: u64,
}

/// What the header's load commands say about where the file's data starts.
struct Layout {
    ncmds: u32,
    sizeofcmds: u32,
    /// Offset of the `__LINKEDIT` segment command, if the image has one.
    linkedit: Option<usize>,
    /// Bytes between the last load command and the first file data, where the
    /// new `LC_CODE_SIGNATURE` goes.
    headroom: usize,
    /// The `LC_CODE_SIGNATURE` command offset, when the file already has one.
    codesig: Option<usize>,
    /// `__TEXT` in the file, and whether the image is a main executable.
    exec: ExecSegment,
}

fn fail(what: &str) -> String {
    format!("error: E-CODESIGN: {what}")
}

fn get_u32(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

fn get_u64(data: &[u8], at: usize) -> u64 {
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

fn layout(data: &[u8]) -> Result<Layout, String> {
    if data.len() < 32 {
        return Err(fail("is shorter than a Mach-O header"));
    }
    let magic = get_u32(data, 0);
    if magic == MH_MAGIC_64.swap_bytes() {
        return Err(fail(
            "is a big-endian Mach-O; the targets are little-endian",
        ));
    }
    if magic != MH_MAGIC_64 {
        return Err(fail("is not a 64-bit Mach-O image"));
    }
    let ncmds = get_u32(data, 16);
    let sizeofcmds = get_u32(data, 20);
    let cmds_end = 32usize + sizeofcmds as usize;
    if cmds_end > data.len() {
        return Err(fail("its load commands run past the end of the file"));
    }
    let mut at = 32usize;
    let mut linkedit = None;
    let mut codesig = None;
    let mut first_data = data.len();
    let mut exec = ExecSegment::default();
    for _ in 0..ncmds {
        if at + 8 > cmds_end {
            return Err(fail("a load command runs past sizeofcmds"));
        }
        let cmd = get_u32(data, at);
        let size = get_u32(data, at + 4) as usize;
        if size < 8 || at + size > cmds_end {
            return Err(fail("a load command has a bad cmdsize"));
        }
        if cmd == LC_SEGMENT_64 {
            if size < 72 {
                return Err(fail("LC_SEGMENT_64 is shorter than its structure"));
            }
            if data[at + 8..at + 24].starts_with(b"__LINKEDIT\0") {
                linkedit = Some(at);
            }
            let fileoff = get_u64(data, at + 40);
            if data[at + 8..at + 24].starts_with(b"__TEXT\0") {
                exec = ExecSegment {
                    base: fileoff,
                    limit: get_u64(data, at + 48),
                    flags: if get_u32(data, 12) == MH_EXECUTE {
                        CS_EXECSEG_MAIN_BINARY
                    } else {
                        0
                    },
                };
            }
            if fileoff > 0 && (fileoff as usize) < first_data {
                first_data = fileoff as usize;
            }
            let nsects = get_u32(data, at + 64) as usize;
            if 72 + nsects * 80 > size {
                return Err(fail("a segment's sections run past its cmdsize"));
            }
            for section in 0..nsects {
                let off = get_u32(data, at + 72 + section * 80 + 48) as usize;
                if off > 0 && off < first_data {
                    first_data = off;
                }
            }
        }
        if cmd == LC_CODE_SIGNATURE {
            codesig = Some(at);
        }
        at += size;
    }
    Ok(Layout {
        ncmds,
        sizeofcmds,
        linkedit,
        headroom: first_data.saturating_sub(cmds_end),
        codesig,
        exec,
    })
}

fn round_up(value: usize, unit: usize) -> usize {
    (value + unit - 1) & !(unit - 1)
}

fn pages(code_limit: usize, shift: u8) -> usize {
    code_limit.div_ceil(1usize << shift)
}

fn sign(
    path: &Path,
    identifier: Option<&str>,
    entitlements: Option<&[u8]>,
    options: Options,
) -> Result<String, String> {
    let data = std::fs::read(path).map_err(|e| fail(&format!("{}: {e}", path.display())))?;
    let l = layout(&data)?;
    if l.codesig.is_some() {
        return Err(fail(&format!(
            "{}: already carries LC_CODE_SIGNATURE; strip it first",
            path.display()
        )));
    }
    if l.headroom < 16 {
        return Err(fail(&format!(
            "{}: no room for LC_CODE_SIGNATURE ({} bytes before the first segment data, 16 needed)",
            path.display(),
            l.headroom
        )));
    }
    let ident = match identifier {
        Some(id) => id.to_string(),
        None => path
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .ok_or_else(|| fail("the path has no file name for the identifier"))?,
    };
    // The entitlements blob is a CS_GenericBlob header followed by the XML.
    // The kernel reader would refuse a malformed or over-limit plist at boot,
    // so a plist the kernel refuses is refused here instead of being signed.
    let ent_blob = match entitlements {
        Some(xml) => {
            crate::entitlements::validate(xml).map_err(|why| fail(&why))?;
            let mut blob = Vec::with_capacity(8 + xml.len());
            blob.extend_from_slice(&CSMAGIC_EMBEDDED_ENTITLEMENTS.to_be_bytes());
            blob.extend_from_slice(&((8 + xml.len()) as u32).to_be_bytes());
            blob.extend_from_slice(xml);
            Some(blob)
        }
        None => None,
    };
    let shift = options.page_shift.unwrap_or(page_shift(&data));
    if !page_shift_accepted(shift, page_shift(&data)) {
        return Err(fail(&format!(
            "{}: the kernel reads no {}-byte pages for this CPU",
            path.display(),
            1usize << shift
        )));
    }
    let (out, blob_len) = signed(data, &l, &ident, ent_blob.as_deref(), options, shift)?;
    std::fs::write(path, &out).map_err(|e| fail(&format!("{}: {e}", path.display())))?;
    Ok(format!(
        "ad-hoc signature, {} code page(s) of {} bytes, {blob_len} byte signature{}",
        pages(round_up(out.len() - blob_len, 16), shift),
        1usize << shift,
        if ent_blob.is_some() {
            " with entitlements"
        } else {
            ""
        }
    ))
}

/// The image with its signature and the signature's length. `shift` is the
/// page the code directory hashes.
fn signed(
    data: Vec<u8>,
    l: &Layout,
    ident: &str,
    ent_blob: Option<&[u8]>,
    options: Options,
    shift: u8,
) -> Result<(Vec<u8>, usize), String> {
    let mut out = data;
    // The hashes cover the finished file up to the blob, so the header's new
    // load command and the grown __LINKEDIT are patched before hashing; the
    // blob's own length is known in advance, which is what lets that work.
    let code_limit = round_up(out.len(), 16);
    out.resize(code_limit, 0);
    let blob_len = superblob_len(ident, code_limit, shift, ent_blob, options);
    let data_off = code_limit;

    let lc = 32 + l.sizeofcmds as usize;
    put_u32(&mut out, lc, LC_CODE_SIGNATURE);
    put_u32(&mut out, lc + 4, 16);
    put_u32(&mut out, lc + 8, data_off as u32);
    put_u32(&mut out, lc + 12, blob_len as u32);
    put_u32(&mut out, 16, l.ncmds + 1);
    put_u32(&mut out, 20, l.sizeofcmds + 16);

    // The signature lives at the end of __LINKEDIT: grow that segment to cover
    // it, as the linker would have, and page-align its vmsize.
    if let Some(at) = l.linkedit {
        let fileoff = get_u64(&out, at + 40);
        let filesize = data_off as u64 + blob_len as u64 - fileoff;
        put_u64(&mut out, at + 48, filesize);
        put_u64(
            &mut out,
            at + 32,
            round_up(filesize as usize, 1usize << shift) as u64,
        );
    }

    let blob = superblob(ident, &out[..code_limit], shift, ent_blob, options, l.exec);
    if blob.len() != blob_len {
        return Err(fail("internal: the superblob length moved between passes"));
    }
    out.extend_from_slice(&blob);
    Ok((out, blob_len))
}

fn special_slots(entitlements: Option<&[u8]>) -> usize {
    if entitlements.is_some() {
        CSSLOT_ENTITLEMENTS as usize
    } else {
        N_SPECIAL_SLOTS
    }
}

fn superblob_len(
    ident: &str,
    code_limit: usize,
    shift: u8,
    entitlements: Option<&[u8]>,
    options: Options,
) -> usize {
    let count = if entitlements.is_some() { 2 } else { 1 };
    let ent_len = entitlements.map_or(0, |b| b.len());
    12 + count * 8
        + options.header()
        + ident.len()
        + 1
        + special_slots(entitlements) * HASH_SIZE
        + pages(code_limit, shift) * HASH_SIZE
        + ent_len
}

fn superblob(
    ident: &str,
    code: &[u8],
    shift: u8,
    entitlements: Option<&[u8]>,
    options: Options,
    exec: ExecSegment,
) -> Vec<u8> {
    let cd = code_directory(ident, code, shift, entitlements, options, exec);
    let count: u32 = if entitlements.is_some() { 2 } else { 1 };
    let ent_len = entitlements.map_or(0, |b| b.len());
    let cd_off = 12 + count as usize * 8;
    let total = cd_off + cd.len() + ent_len;
    let mut out = Vec::with_capacity(total);
    out.extend_from_slice(&CSMAGIC_EMBEDDED_SIGNATURE.to_be_bytes());
    out.extend_from_slice(&(total as u32).to_be_bytes());
    out.extend_from_slice(&count.to_be_bytes());
    out.extend_from_slice(&CSSLOT_CODEDIRECTORY.to_be_bytes());
    out.extend_from_slice(&(cd_off as u32).to_be_bytes());
    if let Some(ent) = entitlements {
        out.extend_from_slice(&CSSLOT_ENTITLEMENTS.to_be_bytes());
        out.extend_from_slice(&((cd_off + cd.len()) as u32).to_be_bytes());
        out.extend_from_slice(&cd);
        out.extend_from_slice(ent);
    } else {
        out.extend_from_slice(&cd);
    }
    out
}

fn code_directory(
    ident: &str,
    code: &[u8],
    shift: u8,
    entitlements: Option<&[u8]>,
    options: Options,
    exec: ExecSegment,
) -> Vec<u8> {
    let slots = pages(code.len(), shift);
    let n_special = special_slots(entitlements);
    let ident_offset = options.header();
    let hash_offset = ident_offset + ident.len() + 1 + n_special * HASH_SIZE;
    let length = hash_offset + slots * HASH_SIZE;
    let mut out = vec![0u8; length];
    out[0..4].copy_from_slice(&CSMAGIC_CODEDIRECTORY.to_be_bytes());
    out[4..8].copy_from_slice(&(length as u32).to_be_bytes());
    let version = if options.runtime {
        CD_VERSION_RUNTIME
    } else {
        CD_VERSION
    };
    out[8..12].copy_from_slice(&version.to_be_bytes());
    out[12..16].copy_from_slice(&options.flags().to_be_bytes());
    out[16..20].copy_from_slice(&(hash_offset as u32).to_be_bytes());
    out[20..24].copy_from_slice(&(ident_offset as u32).to_be_bytes());
    out[24..28].copy_from_slice(&(n_special as u32).to_be_bytes());
    out[28..32].copy_from_slice(&(slots as u32).to_be_bytes());
    out[32..36].copy_from_slice(&(code.len() as u32).to_be_bytes());
    out[36] = HASH_SIZE as u8;
    out[37] = 2; // hashType: SHA-256
    out[38] = 0; // platform: none
    out[39] = shift;
    if options.runtime {
        // teamOffset, spare3, codeLimit64 and preEncryptOffset stay zero: no
        // team, a file below 4 GiB, nothing encrypted.
        out[64..72].copy_from_slice(&exec.base.to_be_bytes());
        out[72..80].copy_from_slice(&exec.limit.to_be_bytes());
        out[80..88].copy_from_slice(&exec.flags.to_be_bytes());
        out[88..92].copy_from_slice(&RUNTIME_VERSION.to_be_bytes());
    }
    // spare2 and the special slots stay zero: an ad-hoc signature has no info
    // plist, requirements or resource directory to hash.
    // The entitlements blob, when present, is hashed in special slot -5.
    out[ident_offset..ident_offset + ident.len()].copy_from_slice(ident.as_bytes());
    if let Some(ent) = entitlements {
        let at = hash_offset - CSSLOT_ENTITLEMENTS as usize * HASH_SIZE;
        out[at..at + HASH_SIZE].copy_from_slice(&sha256(ent));
    }
    for (index, page) in code.chunks(1usize << shift).enumerate() {
        let at = hash_offset + index * HASH_SIZE;
        out[at..at + HASH_SIZE].copy_from_slice(&sha256(page));
    }
    out
}

struct Signature {
    code_limit: usize,
    page_shift: u8,
    cdhash: [u8; CDHASH_SIZE],
    n_code_slots: usize,
    ident: String,
    flags: u32,
    hashes: Vec<[u8; HASH_SIZE]>,
    entitlements_hash: Option<[u8; HASH_SIZE]>,
    entitlements: Option<Vec<u8>>,
}

fn be32(data: &[u8], at: usize) -> u32 {
    u32::from_be_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

fn read_signature(data: &[u8]) -> Result<Signature, String> {
    let l = layout(data)?;
    let at = l
        .codesig
        .ok_or_else(|| fail("carries no LC_CODE_SIGNATURE"))?;
    let data_off = get_u32(data, at + 8) as usize;
    let data_size = get_u32(data, at + 12) as usize;
    if data_off + data_size > data.len() || data_size < 20 {
        return Err(fail("LC_CODE_SIGNATURE lies outside the file"));
    }
    let blob = &data[data_off..data_off + data_size];
    if be32(blob, 0) != CSMAGIC_EMBEDDED_SIGNATURE {
        return Err(fail("the signature is not an embedded-signature SuperBlob"));
    }
    let count = be32(blob, 8) as usize;
    if 12 + count * 8 > blob.len() {
        return Err(fail("the SuperBlob index runs past the blob"));
    }
    let mut cd_at = None;
    let mut ent_at = None;
    for index in 0..count {
        let kind = be32(blob, 12 + index * 8);
        let offset = be32(blob, 16 + index * 8) as usize;
        if kind == CSSLOT_CODEDIRECTORY && offset + CD_HEADER <= blob.len() {
            cd_at = Some(offset);
        }
        if kind == CSSLOT_ENTITLEMENTS {
            if offset + 8 > blob.len() {
                return Err(fail("the entitlements blob lies outside the signature"));
            }
            ent_at = Some(offset);
        }
    }
    let cd = cd_at.ok_or_else(|| fail("the SuperBlob holds no CodeDirectory"))?;
    let cd = &blob[cd..];
    if be32(cd, 0) != CSMAGIC_CODEDIRECTORY {
        return Err(fail("the CodeDirectory magic is wrong"));
    }
    let cd_len = be32(cd, 4) as usize;
    if cd_len > cd.len() || cd_len < CD_HEADER {
        return Err(fail("the CodeDirectory length runs past the blob"));
    }
    let cd = &cd[..cd_len];
    let shift = cd[39];
    if shift != 12 && shift != 14 {
        return Err(fail(&format!(
            "the CodeDirectory page shift {shift} is not 12 or 14"
        )));
    }
    let mut cdhash = [0u8; CDHASH_SIZE];
    cdhash.copy_from_slice(&sha256(cd)[..CDHASH_SIZE]);
    if be32(cd, 8) < CD_VERSION {
        return Err(fail("the CodeDirectory is older than v=0x20100"));
    }
    let hash_size = cd[36] as usize;
    if hash_size != HASH_SIZE || cd[37] != 2 {
        return Err(fail("the CodeDirectory does not use SHA-256 hashes"));
    }
    let hash_offset = be32(cd, 16) as usize;
    let ident_offset = be32(cd, 20) as usize;
    let n_special = be32(cd, 24) as usize;
    let n_code = be32(cd, 28) as usize;
    let code_limit = be32(cd, 32) as usize;
    let header = if be32(cd, 8) >= CD_VERSION_RUNTIME {
        CD_HEADER_RUNTIME
    } else {
        CD_HEADER
    };
    if be32(cd, 12) & CS_RUNTIME != 0 && be32(cd, 8) < CD_VERSION_RUNTIME {
        return Err(fail(
            "the CodeDirectory has the runtime flag in a version without the runtime field",
        ));
    }
    if cd_len < header
        || hash_offset < header + n_special * HASH_SIZE
        || hash_offset + n_code * HASH_SIZE > cd.len()
        || code_limit > data_off
        || ident_offset >= cd.len()
    {
        return Err(fail("the CodeDirectory's offsets are out of range"));
    }
    let ident_end = cd[ident_offset..]
        .iter()
        .position(|b| *b == 0)
        .map(|n| ident_offset + n)
        .unwrap_or(ident_offset);
    let ident = String::from_utf8_lossy(&cd[ident_offset..ident_end]).into_owned();
    let mut hashes = Vec::with_capacity(n_code);
    for index in 0..n_code {
        let at = hash_offset + index * HASH_SIZE;
        let mut hash = [0u8; HASH_SIZE];
        hash.copy_from_slice(&cd[at..at + HASH_SIZE]);
        hashes.push(hash);
    }
    let entitlements = match ent_at {
        Some(at) => {
            if be32(blob, at) != CSMAGIC_EMBEDDED_ENTITLEMENTS {
                return Err(fail("the entitlements blob magic is wrong"));
            }
            let len = be32(blob, at + 4) as usize;
            if len < 8 || at + len > blob.len() {
                return Err(fail("the entitlements blob length runs past the signature"));
            }
            Some(blob[at..at + len].to_vec())
        }
        None => None,
    };
    let entitlements_hash = if n_special >= CSSLOT_ENTITLEMENTS as usize {
        let at = hash_offset - CSSLOT_ENTITLEMENTS as usize * HASH_SIZE;
        let mut hash = [0u8; HASH_SIZE];
        hash.copy_from_slice(&cd[at..at + HASH_SIZE]);
        Some(hash)
    } else {
        None
    };
    Ok(Signature {
        code_limit,
        page_shift: shift,
        cdhash,
        n_code_slots: n_code,
        ident,
        flags: be32(cd, 12),
        hashes,
        entitlements_hash,
        entitlements,
    })
}

fn verify_file(path: &Path) -> Result<String, String> {
    let data = std::fs::read(path).map_err(|e| fail(&format!("{}: {e}", path.display())))?;
    verify(&data)
}

fn verify(data: &[u8]) -> Result<String, String> {
    let sig = read_signature(data)?;
    if sig.flags & CS_ADHOC == 0 {
        return Err(fail("the CodeDirectory is not ad-hoc"));
    }
    if sig.code_limit > data.len() {
        return Err(fail("the signed range runs past the end of the file"));
    }
    if !page_shift_accepted(sig.page_shift, page_shift(data)) {
        return Err(fail(&format!(
            "the CodeDirectory hashes {}-byte pages, not 4096 or this CPU's {}",
            1usize << sig.page_shift,
            1usize << page_shift(data)
        )));
    }
    if sig.n_code_slots != pages(sig.code_limit, sig.page_shift) {
        return Err(fail("the slot count does not match the signed range"));
    }
    for (index, page) in data[..sig.code_limit]
        .chunks(1usize << sig.page_shift)
        .enumerate()
    {
        if sig.hashes[index] != sha256(page) {
            return Err(fail(&format!(
                "page {index} does not match the signature: the file is tampered"
            )));
        }
    }
    match (&sig.entitlements, &sig.entitlements_hash) {
        (Some(ent), Some(hash)) => {
            if *hash != sha256(ent) {
                return Err(fail("the entitlements do not match their hash in slot -5"));
            }
        }
        (Some(_), None) => {
            return Err(fail(
                "the signature carries entitlements but no slot -5 hash",
            ));
        }
        (None, Some(hash)) => {
            if *hash != [0u8; HASH_SIZE] {
                return Err(fail(
                    "slot -5 is not empty but the signature carries no entitlements",
                ));
            }
        }
        (None, None) => {}
    }
    Ok(format!(
        "ad-hoc, identifier \"{}\", {} code page(s), cdhash {}{}{}{}",
        sig.ident,
        sig.n_code_slots,
        hex(&sig.cdhash),
        if sig.entitlements.is_some() {
            ", with entitlements"
        } else {
            ""
        },
        if sig.flags & CS_RUNTIME != 0 {
            ", runtime"
        } else {
            ""
        },
        if sig.flags & CS_REQUIRE_LV != 0 {
            ", library validation"
        } else {
            ""
        }
    ))
}

/// SHA-256 (FIPS 180-4), here so the tool has no dependency the kernel-side
/// verification code would not have.
fn sha256(data: &[u8]) -> [u8; 32] {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];
    let mut h: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ];
    let mut message = data.to_vec();
    let bit_len = (data.len() as u64) * 8;
    message.push(0x80);
    while message.len() % 64 != 56 {
        message.push(0);
    }
    message.extend_from_slice(&bit_len.to_be_bytes());

    for block in message.chunks(64) {
        let mut w = [0u32; 64];
        for (i, word) in block.chunks(4).enumerate() {
            w[i] = u32::from_be_bytes([word[0], word[1], word[2], word[3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }
        let mut v = h;
        for i in 0..64 {
            let s1 = v[4].rotate_right(6) ^ v[4].rotate_right(11) ^ v[4].rotate_right(25);
            let ch = (v[4] & v[5]) ^ (!v[4] & v[6]);
            let t1 = v[7]
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(K[i])
                .wrapping_add(w[i]);
            let s0 = v[0].rotate_right(2) ^ v[0].rotate_right(13) ^ v[0].rotate_right(22);
            let maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            let t2 = s0.wrapping_add(maj);
            v[7] = v[6];
            v[6] = v[5];
            v[5] = v[4];
            v[4] = v[3].wrapping_add(t1);
            v[3] = v[2];
            v[2] = v[1];
            v[1] = v[0];
            v[0] = t1.wrapping_add(t2);
        }
        for (i, word) in v.iter().enumerate() {
            h[i] = h[i].wrapping_add(*word);
        }
    }
    let mut out = [0u8; 32];
    for (i, word) in h.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sha256_known_answers() {
        assert_eq!(
            hex(&sha256(b"")),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
        assert_eq!(
            hex(&sha256(b"abc")),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }

    #[test]
    fn page_count_rounds_up() {
        assert_eq!(pages(0, 14), 0);
        assert_eq!(pages(1, 14), 1);
        assert_eq!(pages(1 << 14, 14), 1);
        assert_eq!(pages((1 << 14) + 1, 14), 2);
        assert_eq!(pages((1 << 14) + 1, 12), 5);
    }

    #[test]
    fn page_shift_follows_the_cpu() {
        let mut header = [0u8; 32];
        header[4..8].copy_from_slice(&CPU_TYPE_X86_64.to_le_bytes());
        assert_eq!(page_shift(&header), 12);
        header[4..8].copy_from_slice(&0x0100_000cu32.to_le_bytes());
        assert_eq!(page_shift(&header), 14);
    }

    #[test]
    fn a_small_page_is_read_for_either_cpu_and_a_large_one_for_its_own() {
        assert!(page_shift_accepted(12, 12));
        assert!(page_shift_accepted(12, 14));
        assert!(page_shift_accepted(14, 14));
        assert!(!page_shift_accepted(14, 12));
    }

    /// A header with no load commands and `size` bytes, for the CPU.
    fn image(cpu: u32, size: usize) -> Vec<u8> {
        let mut data = vec![0x5au8; size];
        data[..32].fill(0);
        put_u32(&mut data, 0, MH_MAGIC_64);
        put_u32(&mut data, 4, cpu);
        data
    }

    fn signed_with(cpu: u32, shift: u8) -> Vec<u8> {
        let data = image(cpu, 0x9000);
        let l = layout(&data).unwrap();
        signed(
            data,
            &l,
            "org.graphyx.pages",
            None,
            Options::default(),
            shift,
        )
        .unwrap()
        .0
    }

    #[test]
    fn a_signature_over_small_pages_verifies_on_a_large_page_cpu() {
        let arm64 = 0x0100_000c;
        let small = signed_with(arm64, 12);
        assert!(verify(&small).unwrap().contains("9 code page(s)"));
        let large = signed_with(arm64, 14);
        assert!(verify(&large).unwrap().contains("3 code page(s)"));
        assert_ne!(
            read_signature(&small).unwrap().cdhash,
            read_signature(&large).unwrap().cdhash
        );
        let mut tampered = small;
        tampered[0x8800] ^= 1;
        assert!(verify(&tampered).unwrap_err().contains("page 8"));
    }

    #[test]
    fn a_signature_over_large_pages_is_refused_on_a_small_page_cpu() {
        let refused = verify(&signed_with(CPU_TYPE_X86_64, 14)).unwrap_err();
        assert!(refused.contains("16384-byte pages"), "{refused}");
    }
}
