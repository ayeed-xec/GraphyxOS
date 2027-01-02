// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! What a Mach-O file says about itself, read for `forge census` (ADR-1090):
//! the libraries it loads, the symbols it binds and from which library, the
//! fixup format, its build version, its code signature and entitlements, and
//! the system calls its own code can be shown to make.
//!
//! The reader takes a thin 64-bit little-endian image or a universal file of
//! such images. Every offset and count comes from the file, so every read is
//! bounds-checked and a file that lies about itself is an error, never a
//! panic and never a guess. Nothing here runs or maps the file.
//!
//! The layouts are the public ones of `<mach-o/loader.h>`, `<mach-o/fat.h>`,
//! `<mach-o/fixup-chains.h>`, `<mach-o/nlist.h>` and xnu's
//! `osfmk/kern/cs_blobs.h`.

use serde::Serialize;
use std::collections::BTreeSet;

const MH_TWOLEVEL: u32 = 0x80;
const MH_MAGIC_64: u32 = 0xfeed_facf;
const MH_MAGIC: u32 = 0xfeed_face;
const FAT_MAGIC: u32 = 0xcafe_babe;
const FAT_MAGIC_64: u32 = 0xcafe_babf;

const CPU_TYPE_X86_64: u32 = 0x0100_0007;
const CPU_TYPE_ARM64: u32 = 0x0100_000c;
const CPU_SUBTYPE_MASK: u32 = 0x00ff_ffff;
const CPU_SUBTYPE_X86_64_H: u32 = 8;
const CPU_SUBTYPE_ARM64E: u32 = 2;

const LC_REQ_DYLD: u32 = 0x8000_0000;
const LC_SYMTAB: u32 = 0x2;
const LC_UNIXTHREAD: u32 = 0x5;
const LC_DYSYMTAB: u32 = 0xb;
const LC_LOAD_DYLIB: u32 = 0xc;
const LC_ID_DYLIB: u32 = 0xd;
const LC_LOAD_DYLINKER: u32 = 0xe;
const LC_SEGMENT_64: u32 = 0x19;
const LC_LOAD_WEAK_DYLIB: u32 = 0x18 | LC_REQ_DYLD;
const LC_RPATH: u32 = 0x1c | LC_REQ_DYLD;
const LC_CODE_SIGNATURE: u32 = 0x1d;
const LC_REEXPORT_DYLIB: u32 = 0x1f | LC_REQ_DYLD;
const LC_LAZY_LOAD_DYLIB: u32 = 0x20;
const LC_ENCRYPTION_INFO_64: u32 = 0x2c;
const LC_DYLD_INFO: u32 = 0x22;
const LC_DYLD_INFO_ONLY: u32 = 0x22 | LC_REQ_DYLD;
const LC_LOAD_UPWARD_DYLIB: u32 = 0x23 | LC_REQ_DYLD;
const LC_VERSION_MIN_MACOSX: u32 = 0x24;
const LC_MAIN: u32 = 0x28 | LC_REQ_DYLD;
const LC_BUILD_VERSION: u32 = 0x32;
const LC_DYLD_EXPORTS_TRIE: u32 = 0x33 | LC_REQ_DYLD;
const LC_DYLD_CHAINED_FIXUPS: u32 = 0x34 | LC_REQ_DYLD;

/// A load command count no real image approaches; a larger one is a lie.
const MAX_COMMANDS: u32 = 65_536;
/// Symbols, imports or exports beyond this are refused, not collected.
const MAX_SYMBOLS: usize = 4_000_000;

/// Bounds-checked little-endian reads over one image.
#[derive(Clone, Copy)]
struct Bytes<'a>(&'a [u8]);

impl<'a> Bytes<'a> {
    fn slice(&self, at: usize, len: usize) -> Result<&'a [u8], String> {
        at.checked_add(len)
            .and_then(|end| self.0.get(at..end))
            .ok_or_else(|| format!("a read of {len} bytes at offset {at:#x} is outside the file"))
    }

    fn u8(&self, at: usize) -> Result<u8, String> {
        Ok(self.slice(at, 1)?[0])
    }

    fn u16(&self, at: usize) -> Result<u16, String> {
        Ok(u16::from_le_bytes(self.slice(at, 2)?.try_into().unwrap()))
    }

    fn u32(&self, at: usize) -> Result<u32, String> {
        Ok(u32::from_le_bytes(self.slice(at, 4)?.try_into().unwrap()))
    }

    fn u64(&self, at: usize) -> Result<u64, String> {
        Ok(u64::from_le_bytes(self.slice(at, 8)?.try_into().unwrap()))
    }

    fn be32(&self, at: usize) -> Result<u32, String> {
        Ok(u32::from_be_bytes(self.slice(at, 4)?.try_into().unwrap()))
    }

    fn be64(&self, at: usize) -> Result<u64, String> {
        Ok(u64::from_be_bytes(self.slice(at, 8)?.try_into().unwrap()))
    }

    /// The NUL-terminated string at `at`; it has to end inside the file.
    fn cstr(&self, at: usize) -> Result<&'a str, String> {
        let rest = self
            .0
            .get(at..)
            .ok_or_else(|| format!("a string at offset {at:#x} is outside the file"))?;
        let end = rest
            .iter()
            .position(|&b| b == 0)
            .ok_or_else(|| format!("the string at offset {at:#x} has no end"))?;
        std::str::from_utf8(&rest[..end])
            .map_err(|_| format!("the string at offset {at:#x} is not UTF-8"))
    }

    /// A region the load commands name by file offset and size.
    fn region(&self, off: u32, size: u32, what: &str) -> Result<Bytes<'a>, String> {
        self.slice(off as usize, size as usize)
            .map(Bytes)
            .map_err(|_| format!("{what} ({size} bytes at {off:#x}) is outside the file"))
    }

    fn uleb(&self, at: &mut usize) -> Result<u64, String> {
        let mut value = 0u64;
        let mut shift = 0u32;
        loop {
            let byte = self.u8(*at)?;
            *at += 1;
            if shift >= 64 || (shift == 63 && byte & 0x7e != 0) {
                return Err(String::from("a ULEB128 number does not fit in 64 bits"));
            }
            value |= u64::from(byte & 0x7f) << shift;
            if byte & 0x80 == 0 {
                return Ok(value);
            }
            shift += 7;
        }
    }

    fn sleb(&self, at: &mut usize) -> Result<i64, String> {
        let mut value = 0i64;
        let mut shift = 0u32;
        loop {
            let byte = self.u8(*at)?;
            *at += 1;
            if shift >= 64 {
                return Err(String::from("an SLEB128 number does not fit in 64 bits"));
            }
            value |= i64::from(byte & 0x7f) << shift;
            shift += 7;
            if byte & 0x80 == 0 {
                if shift < 64 && byte & 0x40 != 0 {
                    value |= -1i64 << shift;
                }
                return Ok(value);
            }
        }
    }
}

/// `X.Y.Z` packed as xxxx.yy.zz, the encoding of every version in a load command.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(into = "String")]
pub struct Version(pub u32);

impl std::fmt::Display for Version {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let (major, minor, patch) = (self.0 >> 16, (self.0 >> 8) & 0xff, self.0 & 0xff);
        write!(f, "{major}.{minor}.{patch}")
    }
}

impl From<Version> for String {
    fn from(version: Version) -> String {
        version.to_string()
    }
}

/// How a load command asks for a library.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum LoadKind {
    Load,
    Weak,
    Reexport,
    Upward,
    Lazy,
}

impl LoadKind {
    pub fn text(self) -> &'static str {
        match self {
            LoadKind::Load => "load",
            LoadKind::Weak => "weak",
            LoadKind::Reexport => "re-export",
            LoadKind::Upward => "upward",
            LoadKind::Lazy => "lazy",
        }
    }
}

/// One `dylib_command`: its own identity (`LC_ID_DYLIB`) or a dependency.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Dylib {
    pub name: String,
    pub current: Version,
    pub compatibility: Version,
    pub kind: LoadKind,
}

/// Which library a bind names: the ordinal of a load command, or one of the
/// special lookups of `<mach-o/loader.h>` (`BIND_SPECIAL_DYLIB_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Source {
    /// The n-th dependency, counted from 1 in load command order.
    Ordinal(u32),
    /// The image itself.
    This,
    MainExecutable,
    /// Every loaded image, in load order.
    FlatLookup,
    /// Every loaded image, coalescing weak definitions.
    WeakLookup,
}

#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize)]
pub struct Import {
    pub name: String,
    pub source: Source,
    /// The image starts without it (`weak_import`).
    pub weak: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum ExportKind {
    Regular,
    ThreadLocal,
    Absolute,
}

/// An entry of the export trie. A re-exported entry names the dependency, by
/// ordinal, that really defines it, and the name it has there.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Export {
    pub name: String,
    pub kind: ExportKind,
    pub weak_definition: bool,
    pub reexport: Option<(u32, String)>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct BuildVersion {
    pub platform: String,
    pub minos: Version,
    pub sdk: Version,
    /// `LC_VERSION_MIN_MACOSX`, what linkers wrote before `LC_BUILD_VERSION`.
    pub legacy: bool,
}

/// How the image tells dyld what to fix up.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum Fixups {
    /// `LC_DYLD_CHAINED_FIXUPS`.
    Chained {
        fixups_version: u32,
        imports_format: u32,
        /// The pointer format of each segment that has fixups, by name.
        pointer_formats: Vec<String>,
        page_sizes: Vec<u16>,
    },
    /// `LC_DYLD_INFO` or `LC_DYLD_INFO_ONLY` opcode streams.
    Opcodes {
        only: bool,
    },
    /// Neither: imports are the undefined symbols of the symbol table.
    SymbolTable,
    None,
}

impl Fixups {
    pub fn text(&self) -> String {
        match self {
            Fixups::Chained {
                fixups_version,
                imports_format,
                pointer_formats,
                page_sizes,
            } => {
                let pages: Vec<String> = page_sizes.iter().map(|p| format!("{p:#x}")).collect();
                format!(
                    "chained fixups version {fixups_version}, imports format {imports_format} ({}), pointer format {}, page size {}",
                    match imports_format {
                        1 => "DYLD_CHAINED_IMPORT",
                        2 => "DYLD_CHAINED_IMPORT_ADDEND",
                        3 => "DYLD_CHAINED_IMPORT_ADDEND64",
                        _ => "unknown",
                    },
                    if pointer_formats.is_empty() {
                        String::from("none (no segment has fixups)")
                    } else {
                        pointer_formats.join(", ")
                    },
                    if pages.is_empty() {
                        String::from("none")
                    } else {
                        pages.join(", ")
                    }
                )
            }
            Fixups::Opcodes { only: true } => String::from("LC_DYLD_INFO_ONLY opcodes"),
            Fixups::Opcodes { only: false } => String::from("LC_DYLD_INFO opcodes"),
            Fixups::SymbolTable => String::from("symbol table only (no dyld fixup command)"),
            Fixups::None => String::from("none"),
        }
    }
}

/// Who vouches for the code, as far as the embedded signature says.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
pub enum SignatureKind {
    Unsigned,
    /// Ad-hoc, written by the linker (`CS_LINKER_SIGNED`).
    LinkerSigned,
    AdHoc,
    /// A CMS signature: the subject common names of its certificates, leaf first
    /// as stored.
    Identity {
        certificates: Vec<String>,
    },
    /// Not ad-hoc and no CMS blob: nothing vouches for it.
    NoAuthority,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Signature {
    pub kind: SignatureKind,
    pub identifier: Option<String>,
    pub team: Option<String>,
    /// `CodeDirectory` flags (`CS_*`).
    pub flags: u32,
    pub version: u32,
    pub hash_type: u8,
    pub page_size: u32,
    /// The entitlement keys of the XML blob, in order.
    pub entitlements: Option<Vec<String>>,
    pub der_entitlements: bool,
}

impl Signature {
    pub fn unsigned() -> Self {
        Signature {
            kind: SignatureKind::Unsigned,
            identifier: None,
            team: None,
            flags: 0,
            version: 0,
            hash_type: 0,
            page_size: 0,
            entitlements: None,
            der_entitlements: false,
        }
    }

    pub fn text(&self) -> String {
        let kind = match &self.kind {
            SignatureKind::Unsigned => return String::from("unsigned"),
            SignatureKind::LinkerSigned => String::from("ad-hoc, linker-signed"),
            SignatureKind::AdHoc => String::from("ad-hoc"),
            SignatureKind::Identity { certificates } if certificates.is_empty() => {
                String::from("identity (CMS, no certificate read)")
            }
            SignatureKind::Identity { certificates } => {
                format!("identity (CMS: {})", certificates.join(" < "))
            }
            SignatureKind::NoAuthority => String::from("not ad-hoc and no CMS signature"),
        };
        let mut text = kind;
        if let Some(identifier) = &self.identifier {
            text.push_str(&format!(", identifier {identifier}"));
        }
        if let Some(team) = &self.team {
            text.push_str(&format!(", team {team}"));
        }
        text.push_str(&format!(
            ", flags {:#x}{}, {} pages of {} bytes",
            self.flags,
            cs_flag_names(self.flags),
            hash_name(self.hash_type),
            self.page_size
        ));
        text
    }
}

fn cs_flag_names(flags: u32) -> String {
    const NAMES: [(u32, &str); 8] = [
        (0x2, "adhoc"),
        (0x100, "hard"),
        (0x200, "kill"),
        (0x800, "restrict"),
        (0x1000, "enforcement"),
        (0x2000, "library-validation"),
        (0x1_0000, "runtime"),
        (0x2_0000, "linker-signed"),
    ];
    let names: Vec<&str> = NAMES
        .iter()
        .filter(|(bit, _)| flags & bit != 0)
        .map(|(_, name)| *name)
        .collect();
    if names.is_empty() {
        String::new()
    } else {
        format!(" ({})", names.join(", "))
    }
}

fn hash_name(hash_type: u8) -> &'static str {
    match hash_type {
        1 => "SHA-1",
        2 => "SHA-256",
        3 => "SHA-256 truncated",
        4 => "SHA-384",
        _ => "unknown hash",
    }
}

/// A trap instruction in the image's own code, with its number when the
/// instruction before it loads one.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize)]
pub struct Trap {
    /// `unix`, `mach`, `machdep` or `diag`.
    pub class: &'static str,
    pub number: i64,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct Traps {
    /// Distinct numbers the code loads right before a trap instruction.
    pub shown: BTreeSet<Trap>,
    /// Trap instructions whose number is not a constant beside them.
    pub unknown: u32,
}

/// One architecture of a file.
#[derive(Debug, Clone, Serialize)]
pub struct Image {
    /// `x86_64`, `x86_64h`, `arm64`, `arm64e`.
    pub arch: String,
    pub filetype: String,
    pub flags: u32,
    pub build: Vec<BuildVersion>,
    pub id: Option<Dylib>,
    pub dylibs: Vec<Dylib>,
    pub rpaths: Vec<String>,
    pub dylinker: Option<String>,
    /// `LC_MAIN`, `LC_UNIXTHREAD` or neither.
    pub entry: &'static str,
    pub fixups: Fixups,
    pub imports: Vec<Import>,
    pub exports: Vec<Export>,
    pub signature: Signature,
    pub traps: Traps,
    /// Sections whose presence decides what the system has to provide:
    /// `thread-local variables`, `Objective-C`, `Swift`, `initializers`.
    pub features: Vec<&'static str>,
    pub encrypted: bool,
}

/// Every image of a file: one for a thin file, one per slice of a universal one.
pub fn read(data: &[u8]) -> Result<Vec<Image>, String> {
    let whole = Bytes(data);
    let magic = whole
        .be32(0)
        .map_err(|_| String::from("is shorter than a Mach-O header"))?;
    match magic {
        FAT_MAGIC | FAT_MAGIC_64 => {
            let count = whole.be32(4)?;
            // A Java class file has the same magic and a version where the
            // count is; no universal file has this many slices.
            if count == 0 || count > 32 {
                return Err(format!(
                    "has the universal magic but {count} slices: not a universal Mach-O file"
                ));
            }
            let wide = magic == FAT_MAGIC_64;
            let step = if wide { 32 } else { 20 };
            let mut images = Vec::new();
            for index in 0..count as usize {
                let at = 8 + index * step;
                let (offset, size) = if wide {
                    (whole.be64(at + 8)?, whole.be64(at + 16)?)
                } else {
                    (
                        u64::from(whole.be32(at + 8)?),
                        u64::from(whole.be32(at + 12)?),
                    )
                };
                let slice = usize::try_from(offset)
                    .ok()
                    .zip(usize::try_from(size).ok())
                    .and_then(|(offset, size)| whole.slice(offset, size).ok())
                    .ok_or_else(|| format!("slice {index} of the universal file is outside it"))?;
                images.push(thin(slice).map_err(|e| format!("slice {index}: {e}"))?);
            }
            Ok(images)
        }
        _ => Ok(vec![thin(data)?]),
    }
}

fn thin(data: &[u8]) -> Result<Image, String> {
    const HEADER: usize = 32;
    let file = Bytes(data);
    match file.u32(0) {
        Ok(MH_MAGIC_64) => {}
        Ok(MH_MAGIC) => return Err(String::from("is a 32-bit Mach-O file, which is not read")),
        Ok(magic) if magic.swap_bytes() == MH_MAGIC_64 || magic.swap_bytes() == MH_MAGIC => {
            return Err(String::from(
                "is a big-endian Mach-O file, which is not read",
            ));
        }
        _ => return Err(String::from("is not a Mach-O file")),
    }
    let cputype = file.u32(4)?;
    let cpusubtype = file.u32(8)? & CPU_SUBTYPE_MASK;
    let arch = match (cputype, cpusubtype) {
        (CPU_TYPE_X86_64, CPU_SUBTYPE_X86_64_H) => String::from("x86_64h"),
        (CPU_TYPE_X86_64, _) => String::from("x86_64"),
        (CPU_TYPE_ARM64, CPU_SUBTYPE_ARM64E) => String::from("arm64e"),
        (CPU_TYPE_ARM64, _) => String::from("arm64"),
        _ => return Err(format!("is for CPU type {cputype:#x}, which is not read")),
    };
    let filetype = match file.u32(12)? {
        1 => String::from("object"),
        2 => String::from("executable"),
        6 => String::from("dylib"),
        7 => String::from("dylinker"),
        8 => String::from("bundle"),
        9 => String::from("dylib stub"),
        10 => String::from("dSYM"),
        11 => String::from("kext bundle"),
        12 => String::from("file set"),
        other => format!("file type {other}"),
    };
    let ncmds = file.u32(16)?;
    let sizeofcmds = file.u32(20)? as usize;
    let flags = file.u32(24)?;
    if ncmds > MAX_COMMANDS {
        return Err(format!("claims {ncmds} load commands"));
    }
    let commands = Bytes(
        file.slice(HEADER, sizeofcmds)
            .map_err(|_| String::from("its load commands run past the end of the file"))?,
    );

    let mut image = Image {
        arch,
        filetype,
        flags,
        build: Vec::new(),
        id: None,
        dylibs: Vec::new(),
        rpaths: Vec::new(),
        dylinker: None,
        entry: "none",
        fixups: Fixups::None,
        imports: Vec::new(),
        exports: Vec::new(),
        signature: Signature::unsigned(),
        traps: Traps::default(),
        features: Vec::new(),
        encrypted: false,
    };
    let mut segments: Vec<String> = Vec::new();
    let mut code: Vec<(usize, usize)> = Vec::new();
    let mut features: BTreeSet<&'static str> = BTreeSet::new();
    let mut symtab: Option<(u32, u32, u32, u32)> = None;
    let mut undefined: Option<(u32, u32)> = None;
    let mut dyld_info: Option<(bool, [(u32, u32); 4])> = None;
    let mut chained: Option<(u32, u32)> = None;
    let mut exports_trie: Option<(u32, u32)> = None;
    let mut signature: Option<(u32, u32)> = None;

    let mut at = 0usize;
    for index in 0..ncmds {
        let cmd = commands
            .u32(at)
            .map_err(|_| format!("load command {index} starts past the load commands"))?;
        let size = commands.u32(at + 4)? as usize;
        // dyld asks no more of a size than this and the bounds below.
        if size < 8 {
            return Err(format!("load command {index} has cmdsize {size}"));
        }
        let lc = Bytes(
            commands
                .slice(at, size)
                .map_err(|_| format!("load command {index} runs past the load commands"))?,
        );
        // The string of a load command starts at an offset its first field gives.
        let lc_str = |field: usize| -> Result<String, String> {
            let start = lc.u32(field)? as usize;
            if start < field + 4 {
                return Err(format!(
                    "load command {index} has a string inside its own fields"
                ));
            }
            let text =
                lc.0.get(start..)
                    .ok_or_else(|| format!("load command {index} has a string outside itself"))?;
            let text = text.split(|&b| b == 0).next().unwrap_or(&[]);
            std::str::from_utf8(text)
                .map(str::to_string)
                .map_err(|_| format!("load command {index} has a string that is not UTF-8"))
        };
        match cmd {
            LC_SEGMENT_64 => {
                let name = fixed_name(lc.slice(8, 16)?);
                let nsects = lc.u32(64)? as usize;
                for section in 0..nsects {
                    let sect = 72 + section * 80;
                    let sectname = fixed_name(lc.slice(sect, 16)?);
                    let offset = lc.u32(sect + 48)? as usize;
                    let length = lc.u64(sect + 40)?;
                    let sflags = lc.u32(sect + 64)?;
                    match sflags & 0xff {
                        // S_THREAD_LOCAL_REGULAR .. S_THREAD_LOCAL_INIT_FUNCTION_POINTERS
                        0x11..=0x15 => {
                            features.insert("thread-local variables");
                        }
                        // S_MOD_INIT_FUNC_POINTERS, S_INIT_FUNC_OFFSETS
                        0x9 | 0x16 => {
                            features.insert("initializers");
                        }
                        _ => {}
                    }
                    if sectname.starts_with("__objc_") {
                        features.insert("Objective-C");
                    }
                    if sectname.starts_with("__swift") {
                        features.insert("Swift");
                    }
                    // S_ATTR_PURE_INSTRUCTIONS: the section holds only machine code.
                    // A zero-fill section (S_ZEROFILL and its kin) has no bytes.
                    if sflags & 0x8000_0000 != 0 && offset != 0 {
                        let length = usize::try_from(length)
                            .map_err(|_| format!("section {sectname} is larger than the file"))?;
                        file.slice(offset, length).map_err(|_| {
                            format!("section {name},{sectname} is outside the file")
                        })?;
                        code.push((offset, length));
                    }
                }
                segments.push(name);
            }
            LC_ID_DYLIB | LC_LOAD_DYLIB | LC_LOAD_WEAK_DYLIB | LC_REEXPORT_DYLIB
            | LC_LOAD_UPWARD_DYLIB | LC_LAZY_LOAD_DYLIB => {
                let dylib = Dylib {
                    name: lc_str(8)?,
                    current: Version(lc.u32(16)?),
                    compatibility: Version(lc.u32(20)?),
                    kind: match cmd {
                        LC_LOAD_WEAK_DYLIB => LoadKind::Weak,
                        LC_REEXPORT_DYLIB => LoadKind::Reexport,
                        LC_LOAD_UPWARD_DYLIB => LoadKind::Upward,
                        LC_LAZY_LOAD_DYLIB => LoadKind::Lazy,
                        _ => LoadKind::Load,
                    },
                };
                if dylib.name.is_empty() {
                    return Err(format!("load command {index} names no library"));
                }
                if cmd == LC_ID_DYLIB {
                    image.id = Some(dylib);
                } else {
                    image.dylibs.push(dylib);
                }
            }
            LC_LOAD_DYLINKER => image.dylinker = Some(lc_str(8)?),
            LC_RPATH => image.rpaths.push(lc_str(8)?),
            LC_MAIN => image.entry = "LC_MAIN",
            LC_UNIXTHREAD => image.entry = "LC_UNIXTHREAD",
            LC_SYMTAB => {
                symtab = Some((lc.u32(8)?, lc.u32(12)?, lc.u32(16)?, lc.u32(20)?));
            }
            LC_DYSYMTAB => undefined = Some((lc.u32(24)?, lc.u32(28)?)),
            LC_DYLD_INFO | LC_DYLD_INFO_ONLY => {
                // bind, weak bind, lazy bind, export: offset and size each.
                dyld_info = Some((
                    cmd == LC_DYLD_INFO_ONLY,
                    [
                        (lc.u32(16)?, lc.u32(20)?),
                        (lc.u32(24)?, lc.u32(28)?),
                        (lc.u32(32)?, lc.u32(36)?),
                        (lc.u32(40)?, lc.u32(44)?),
                    ],
                ));
            }
            LC_DYLD_CHAINED_FIXUPS => chained = Some((lc.u32(8)?, lc.u32(12)?)),
            LC_DYLD_EXPORTS_TRIE => exports_trie = Some((lc.u32(8)?, lc.u32(12)?)),
            LC_CODE_SIGNATURE => signature = Some((lc.u32(8)?, lc.u32(12)?)),
            LC_ENCRYPTION_INFO_64 => image.encrypted = lc.u32(16)? != 0,
            LC_BUILD_VERSION => image.build.push(BuildVersion {
                platform: platform_name(lc.u32(8)?),
                minos: Version(lc.u32(12)?),
                sdk: Version(lc.u32(16)?),
                legacy: false,
            }),
            LC_VERSION_MIN_MACOSX => image.build.push(BuildVersion {
                platform: platform_name(1),
                minos: Version(lc.u32(8)?),
                sdk: Version(lc.u32(12)?),
                legacy: true,
            }),
            _ => {}
        }
        at += size;
    }
    if at != sizeofcmds {
        return Err(String::from(
            "its load commands do not fill the size the header gives",
        ));
    }

    let mut imports: BTreeSet<Import> = BTreeSet::new();
    if let Some((off, size)) = chained {
        let region = file.region(off, size, "the chained fixups")?;
        image.fixups = chained_fixups(region, &segments, image.dylibs.len(), &mut imports)?;
    } else if let Some((only, streams)) = dyld_info {
        image.fixups = Fixups::Opcodes { only };
        let [bind, weak, lazy, export] = streams;
        for (stream, what, is_weak) in [
            (bind, "the bind opcodes", false),
            (weak, "the weak bind opcodes", true),
            (lazy, "the lazy bind opcodes", false),
        ] {
            if stream.1 != 0 {
                bind_opcodes(
                    file.region(stream.0, stream.1, what)?,
                    is_weak,
                    image.dylibs.len(),
                    &mut imports,
                )
                .map_err(|e| format!("{what}: {e}"))?;
            }
        }
        if export.1 != 0 && exports_trie.is_none() {
            exports_trie = Some(export);
        }
    } else if let Some((symoff, nsyms, stroff, strsize)) = symtab {
        let strings = file.region(stroff, strsize, "the string table")?;
        let (first, count) = undefined.unwrap_or((0, nsyms));
        if first.checked_add(count).is_none_or(|end| end > nsyms) {
            return Err(String::from(
                "the undefined symbols are outside the symbol table",
            ));
        }
        if count as usize > MAX_SYMBOLS {
            return Err(format!("claims {count} undefined symbols"));
        }
        for n in first..first + count {
            let entry = symoff as usize + n as usize * 16;
            let n_type = file.u8(entry + 4)?;
            // N_STAB entries are debugging records; N_EXT and N_UNDF make an import.
            if n_type & 0xe0 != 0 || n_type & 0x0e != 0 || n_type & 0x01 == 0 {
                continue;
            }
            let n_desc = file.u16(entry + 6)?;
            let name = strings.cstr(file.u32(entry)? as usize)?;
            let ordinal = match image.filetype.as_str() {
                // No library is chosen before the link; the byte may hold the
                // alignment of a common symbol.
                "object" => 0,
                _ if image.flags & MH_TWOLEVEL == 0 => -2,
                _ => symbol_table_ordinal(n_desc),
            };
            imports.insert(Import {
                name: name.to_string(),
                source: source_of(ordinal, image.dylibs.len())
                    .map_err(|e| format!("the symbol {name}: {e}"))?,
                weak: n_desc & 0x40 != 0,
            });
        }
        if !imports.is_empty() {
            image.fixups = Fixups::SymbolTable;
        }
    }
    image.imports = imports.into_iter().collect();

    if let Some((off, size)) = exports_trie {
        if size != 0 {
            let trie = file.region(off, size, "the export trie")?;
            image.exports = export_trie(trie).map_err(|e| format!("the export trie: {e}"))?;
        }
    }
    if let Some((off, size)) = signature {
        let blob = file.region(off, size, "the code signature")?;
        image.signature = code_signature(blob).map_err(|e| format!("the code signature: {e}"))?;
    }
    for (offset, length) in code {
        scan_traps(
            &image.arch,
            &data[offset..offset + length],
            &mut image.traps,
        );
    }
    image.features = features.into_iter().collect();
    Ok(image)
}

/// A 16-byte segment or section name: NUL-padded, not NUL-terminated.
fn fixed_name(bytes: &[u8]) -> String {
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..end]).into_owned()
}

fn platform_name(platform: u32) -> String {
    match platform {
        1 => String::from("macOS"),
        2 => String::from("iOS"),
        3 => String::from("tvOS"),
        4 => String::from("watchOS"),
        5 => String::from("bridgeOS"),
        6 => String::from("Mac Catalyst"),
        7 => String::from("iOS simulator"),
        8 => String::from("tvOS simulator"),
        9 => String::from("watchOS simulator"),
        10 => String::from("DriverKit"),
        11 => String::from("visionOS"),
        12 => String::from("visionOS simulator"),
        other => format!("platform {other}"),
    }
}

/// Where a bind looks: a positive ordinal is a load command, zero and below the
/// special lookups. An ordinal past the last library, or a special number the
/// format does not define, is refused, as dyld refuses the image
/// (`invalidBindState` in `MachOAnalyzer.cpp`).
fn source_of(ordinal: i64, dylibs: usize) -> Result<Source, String> {
    match ordinal {
        0 => Ok(Source::This),
        -1 => Ok(Source::MainExecutable),
        -2 => Ok(Source::FlatLookup),
        -3 => Ok(Source::WeakLookup),
        n if n < 0 => Err(format!("special library ordinal {n} is not defined")),
        n => u32::try_from(n)
            .ok()
            .filter(|&n| n as usize <= dylibs)
            .map(Source::Ordinal)
            .ok_or_else(|| {
                format!("library ordinal {n} is too large: the image loads {dylibs} libraries")
            }),
    }
}

/// The ordinal in the high byte of a symbol's `n_desc`. Every value but three
/// counts load commands, so an image may name up to 253 (`MAX_LIBRARY_ORDINAL`).
fn symbol_table_ordinal(n_desc: u16) -> i64 {
    match n_desc >> 8 {
        0xff => -1, // EXECUTABLE_ORDINAL
        0xfe => -2, // DYNAMIC_LOOKUP_ORDINAL
        n => i64::from(n),
    }
}

/// The ordinal of a chained import, stored in `bits` bits. dyld reads only the
/// last 15 values as negative (`forEachChainedFixupTarget` in `MachOFile.cpp`).
fn chained_ordinal(value: u16, bits: u32) -> i64 {
    let end = 1i64 << bits;
    let value = i64::from(value);
    if value > end - 16 {
        value - end
    } else {
        value
    }
}

fn pointer_format_name(format: u16) -> String {
    let name = match format {
        1 => "DYLD_CHAINED_PTR_ARM64E",
        2 => "DYLD_CHAINED_PTR_64",
        3 => "DYLD_CHAINED_PTR_32",
        4 => "DYLD_CHAINED_PTR_32_CACHE",
        5 => "DYLD_CHAINED_PTR_32_FIRMWARE",
        6 => "DYLD_CHAINED_PTR_64_OFFSET",
        7 => "DYLD_CHAINED_PTR_ARM64E_KERNEL",
        8 => "DYLD_CHAINED_PTR_64_KERNEL_CACHE",
        9 => "DYLD_CHAINED_PTR_ARM64E_USERLAND",
        10 => "DYLD_CHAINED_PTR_ARM64E_FIRMWARE",
        11 => "DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE",
        12 => "DYLD_CHAINED_PTR_ARM64E_USERLAND24",
        13 => "DYLD_CHAINED_PTR_ARM64E_SHARED_CACHE",
        14 => "DYLD_CHAINED_PTR_ARM64E_SEGMENTED",
        _ => return format!("pointer format {format}"),
    };
    String::from(name)
}

/// `dyld_chained_fixups_header`, its imports table and the per-segment starts.
fn chained_fixups(
    region: Bytes<'_>,
    segments: &[String],
    dylibs: usize,
    imports: &mut BTreeSet<Import>,
) -> Result<Fixups, String> {
    let fixups_version = region.u32(0)?;
    let starts_offset = region.u32(4)? as usize;
    let imports_offset = region.u32(8)? as usize;
    let symbols_offset = region.u32(12)? as usize;
    let imports_count = region.u32(16)? as usize;
    let imports_format = region.u32(20)?;
    let symbols_format = region.u32(24)?;
    if fixups_version != 0 {
        return Err(format!(
            "the chained fixups have version {fixups_version}, which is not read"
        ));
    }
    if symbols_format != 0 {
        return Err(String::from(
            "the chained fixups compress their symbol names, which is not read",
        ));
    }
    if imports_count > MAX_SYMBOLS {
        return Err(format!("the chained fixups claim {imports_count} imports"));
    }
    let entry_size = match imports_format {
        1 => 4,
        2 => 8,
        3 => 16,
        other => {
            return Err(format!(
                "the chained fixups use imports format {other}, which is not defined"
            ));
        }
    };
    for n in 0..imports_count {
        let at = imports_offset + n * entry_size;
        let (ordinal, weak, name_offset) = if imports_format == 3 {
            let raw = region.u64(at)?;
            (
                chained_ordinal(raw as u16, 16),
                raw & (1 << 16) != 0,
                (raw >> 32) as usize,
            )
        } else {
            let raw = region.u32(at)?;
            (
                chained_ordinal(raw as u16 & 0xff, 8),
                raw & (1 << 8) != 0,
                (raw >> 9) as usize,
            )
        };
        let name = region
            .cstr(symbols_offset + name_offset)
            .map_err(|e| format!("import {n} of the chained fixups: {e}"))?;
        imports.insert(Import {
            name: name.to_string(),
            source: source_of(ordinal, dylibs)
                .map_err(|e| format!("import {n} of the chained fixups: {e}"))?,
            weak,
        });
    }

    let mut pointer_formats: Vec<String> = Vec::new();
    let mut page_sizes: Vec<u16> = Vec::new();
    let seg_count = region.u32(starts_offset)? as usize;
    if seg_count > segments.len().max(256) {
        return Err(format!("the chained fixups claim {seg_count} segments"));
    }
    for segment in 0..seg_count {
        let info = region.u32(starts_offset + 4 + segment * 4)? as usize;
        if info == 0 {
            continue;
        }
        let at = starts_offset + info;
        let page_size = region.u16(at + 4)?;
        let format = region.u16(at + 6)?;
        let label = format!(
            "{} in {}",
            pointer_format_name(format),
            segments
                .get(segment)
                .map_or("an unnamed segment", String::as_str)
        );
        if !pointer_formats.contains(&label) {
            pointer_formats.push(label);
        }
        if !page_sizes.contains(&page_size) {
            page_sizes.push(page_size);
        }
    }
    Ok(Fixups::Chained {
        fixups_version,
        imports_format,
        pointer_formats,
        page_sizes,
    })
}

/// The bind opcodes of `LC_DYLD_INFO`: each `DO_BIND` names the current symbol
/// and library. In the weak stream no library is named: dyld searches every image.
fn bind_opcodes(
    stream: Bytes<'_>,
    weak_stream: bool,
    dylibs: usize,
    imports: &mut BTreeSet<Import>,
) -> Result<(), String> {
    let mut at = 0usize;
    let mut ordinal = 0i64;
    let mut name: Option<&str> = None;
    let mut weak = false;
    // A strong definition that overrides weak ones elsewhere: not an import.
    let mut defines = false;
    while at < stream.0.len() {
        let byte = stream.u8(at)?;
        at += 1;
        let (opcode, imm) = (byte & 0xf0, byte & 0x0f);
        let mut bind = false;
        match opcode {
            // DONE ends the plain streams; the lazy stream has one per symbol.
            0x00 => {}
            0x10 => ordinal = i64::from(imm),
            // Past i64 is past every library as well, and is refused where it is used.
            0x20 => ordinal = i64::try_from(stream.uleb(&mut at)?).unwrap_or(i64::MAX),
            0x30 => {
                ordinal = if imm == 0 {
                    0
                } else {
                    i64::from((imm | 0xf0) as i8)
                }
            }
            0x40 => {
                let text = stream.cstr(at)?;
                at += text.len() + 1;
                name = Some(text);
                weak = imm & 0x1 != 0;
                defines = imm & 0x8 != 0;
            }
            0x50 => {}
            0x60 => {
                stream.sleb(&mut at)?;
            }
            0x70 | 0x80 => {
                stream.uleb(&mut at)?;
            }
            0x90 | 0xb0 => bind = true,
            0xa0 => {
                stream.uleb(&mut at)?;
                bind = true;
            }
            0xc0 => {
                stream.uleb(&mut at)?;
                stream.uleb(&mut at)?;
                bind = true;
            }
            // THREADED: SET_BIND_ORDINAL_TABLE_SIZE_ULEB, then APPLY.
            0xd0 => match imm {
                0 => {
                    stream.uleb(&mut at)?;
                }
                1 => {}
                other => return Err(format!("threaded sub-opcode {other} is not defined")),
            },
            other => return Err(format!("opcode {other:#x} is not defined")),
        }
        if bind && !defines {
            let name = name.ok_or("a bind comes before any symbol name")?;
            imports.insert(Import {
                name: name.to_string(),
                source: if weak_stream {
                    Source::WeakLookup
                } else {
                    source_of(ordinal, dylibs)?
                },
                weak,
            });
        }
    }
    Ok(())
}

/// Every terminal of the export trie. The trie is a graph of offsets the file
/// chooses, so each node is visited once and the walk cannot loop.
fn export_trie(trie: Bytes<'_>) -> Result<Vec<Export>, String> {
    let mut exports = Vec::new();
    let mut seen: BTreeSet<usize> = BTreeSet::new();
    let mut work: Vec<(usize, String)> = vec![(0, String::new())];
    while let Some((node, prefix)) = work.pop() {
        if !seen.insert(node) {
            return Err(format!("node {node:#x} is reached twice"));
        }
        let mut at = node;
        let terminal = trie.uleb(&mut at)? as usize;
        let children = at.checked_add(terminal).ok_or("a node's size overflows")?;
        if terminal != 0 {
            let flags = trie.uleb(&mut at)?;
            let kind = match flags & 0x3 {
                0 => ExportKind::Regular,
                1 => ExportKind::ThreadLocal,
                2 => ExportKind::Absolute,
                _ => return Err(format!("{prefix} has an undefined export kind")),
            };
            let reexport = if flags & 0x8 != 0 {
                let ordinal = trie.uleb(&mut at)?;
                let imported = trie.cstr(at)?;
                let ordinal =
                    u32::try_from(ordinal).map_err(|_| format!("{prefix} has a bad ordinal"))?;
                Some((
                    ordinal,
                    if imported.is_empty() {
                        prefix.clone()
                    } else {
                        imported.to_string()
                    },
                ))
            } else {
                None
            };
            if exports.len() >= MAX_SYMBOLS {
                return Err(String::from("too many exports"));
            }
            exports.push(Export {
                name: prefix.clone(),
                kind,
                weak_definition: flags & 0x4 != 0,
                reexport,
            });
        }
        let mut at = children;
        let count = trie.u8(at)?;
        at += 1;
        for _ in 0..count {
            let edge = trie.cstr(at)?;
            at += edge.len() + 1;
            let child = trie.uleb(&mut at)? as usize;
            work.push((child, format!("{prefix}{edge}")));
        }
    }
    exports.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(exports)
}

const CSMAGIC_EMBEDDED_SIGNATURE: u32 = 0xfade_0cc0;
const CSMAGIC_CODEDIRECTORY: u32 = 0xfade_0c02;
const CSMAGIC_EMBEDDED_ENTITLEMENTS: u32 = 0xfade_7171;
const CSMAGIC_BLOBWRAPPER: u32 = 0xfade_0b01;
const CSSLOT_CODEDIRECTORY: u32 = 0;
const CSSLOT_ENTITLEMENTS: u32 = 5;
const CSSLOT_DER_ENTITLEMENTS: u32 = 7;
const CSSLOT_SIGNATURESLOT: u32 = 0x1_0000;
const CS_ADHOC: u32 = 0x2;
const CS_LINKER_SIGNED: u32 = 0x2_0000;

/// The embedded signature `SuperBlob`: the first `CodeDirectory`, the
/// entitlements and whether a CMS signature stands behind them. Nothing is
/// verified here; this says what the file claims.
fn code_signature(blob: Bytes<'_>) -> Result<Signature, String> {
    if blob.be32(0)? != CSMAGIC_EMBEDDED_SIGNATURE {
        return Err(String::from("is not an embedded signature SuperBlob"));
    }
    let length = blob.be32(4)? as usize;
    let blob = Bytes(
        blob.slice(0, length)
            .map_err(|_| String::from("is longer than its load command says"))?,
    );
    let count = blob.be32(8)? as usize;
    if count > 64 {
        return Err(format!("claims {count} blobs"));
    }
    let mut signature = Signature::unsigned();
    let mut directory = false;
    let mut cms: Option<&[u8]> = None;
    for index in 0..count {
        let slot = blob.be32(12 + index * 8)?;
        let offset = blob.be32(16 + index * 8)? as usize;
        let magic = blob.be32(offset)?;
        let size = blob.be32(offset + 4)? as usize;
        if size < 8 {
            return Err(format!("blob {index} is shorter than its own header"));
        }
        let body = Bytes(
            blob.slice(offset, size)
                .map_err(|_| format!("blob {index} is outside the signature"))?,
        );
        match slot {
            CSSLOT_CODEDIRECTORY => {
                if magic != CSMAGIC_CODEDIRECTORY {
                    return Err(String::from("the CodeDirectory slot holds something else"));
                }
                signature.version = body.be32(8)?;
                signature.flags = body.be32(12)?;
                let ident = body.be32(20)? as usize;
                signature.identifier = Some(body.cstr(ident)?.to_string());
                signature.hash_type = body.u8(37)?;
                let shift = body.u8(39)?;
                signature.page_size = if shift == 0 || shift > 30 {
                    0
                } else {
                    1 << shift
                };
                // teamOffset exists from version 0x20200 on.
                if signature.version >= 0x2_0200 {
                    let team = body.be32(48)? as usize;
                    if team != 0 {
                        signature.team = Some(body.cstr(team)?.to_string());
                    }
                }
                directory = true;
            }
            CSSLOT_ENTITLEMENTS => {
                if magic != CSMAGIC_EMBEDDED_ENTITLEMENTS {
                    return Err(String::from("the entitlements slot holds something else"));
                }
                signature.entitlements = Some(entitlement_keys(&body.0[8..])?);
            }
            CSSLOT_DER_ENTITLEMENTS => signature.der_entitlements = true,
            CSSLOT_SIGNATURESLOT => {
                if magic != CSMAGIC_BLOBWRAPPER {
                    return Err(String::from("the signature slot holds something else"));
                }
                cms = Some(&body.0[8..]);
            }
            _ => {}
        }
    }
    if !directory {
        return Err(String::from("has no CodeDirectory"));
    }
    signature.kind = if signature.flags & CS_ADHOC != 0 {
        if signature.flags & CS_LINKER_SIGNED != 0 {
            SignatureKind::LinkerSigned
        } else {
            SignatureKind::AdHoc
        }
    } else {
        match cms {
            Some(cms) if !cms.is_empty() => SignatureKind::Identity {
                certificates: cms_subjects(cms).unwrap_or_default(),
            },
            _ => SignatureKind::NoAuthority,
        }
    };
    Ok(signature)
}

/// The keys of the top-level dictionary of an entitlements plist, in order.
/// The text between `<key>` and `</key>` at depth one of the first `<dict>`.
fn entitlement_keys(xml: &[u8]) -> Result<Vec<String>, String> {
    let text = std::str::from_utf8(xml).map_err(|_| "the entitlements are not UTF-8")?;
    let mut keys = Vec::new();
    let mut depth = 0usize;
    let mut rest = text;
    while let Some(open) = rest.find('<') {
        rest = &rest[open + 1..];
        let close = rest.find('>').ok_or("the entitlements end inside a tag")?;
        let tag = &rest[..close];
        rest = &rest[close + 1..];
        // Declarations, comments and self-closing elements hold nothing.
        if tag.starts_with('?') || tag.starts_with('!') || tag.ends_with('/') {
            continue;
        }
        let name = tag.split_ascii_whitespace().next().unwrap_or("");
        match name {
            "dict" | "array" => depth += 1,
            "/dict" | "/array" => depth = depth.saturating_sub(1),
            "key" if depth == 1 => {
                let end = rest.find("</key>").ok_or("an entitlement key has no end")?;
                keys.push(rest[..end].to_string());
                rest = &rest[end..];
            }
            _ => {}
        }
    }
    Ok(keys)
}

/// One DER element: its tag, and its contents as a sub-slice.
fn der(data: &[u8]) -> Option<(u8, &[u8], &[u8])> {
    let (&tag, rest) = data.split_first()?;
    let (&first, rest) = rest.split_first()?;
    let (length, rest) = if first & 0x80 == 0 {
        (usize::from(first), rest)
    } else {
        let count = usize::from(first & 0x7f);
        if count == 0 || count > 4 || rest.len() < count {
            return None;
        }
        let length = rest[..count]
            .iter()
            .fold(0usize, |acc, &b| (acc << 8) | usize::from(b));
        (length, &rest[count..])
    };
    if rest.len() < length {
        return None;
    }
    Some((tag, &rest[..length], &rest[length..]))
}

/// The subject common name of every certificate a CMS `SignedData` carries
/// (RFC 5652 section 5.1, RFC 5280 section 4.1), in the order stored.
fn cms_subjects(cms: &[u8]) -> Option<Vec<String>> {
    const SEQUENCE: u8 = 0x30;
    const SET: u8 = 0x31;
    const CONTEXT_0: u8 = 0xa0;
    const COMMON_NAME: [u8; 3] = [0x55, 0x04, 0x03];
    // ContentInfo ::= SEQUENCE { contentType, [0] EXPLICIT SignedData }
    let (tag, content_info, _) = der(cms)?;
    if tag != SEQUENCE {
        return None;
    }
    let (_, _, rest) = der(content_info)?;
    let (tag, wrapped, _) = der(rest)?;
    if tag != CONTEXT_0 {
        return None;
    }
    let (tag, signed_data, _) = der(wrapped)?;
    if tag != SEQUENCE {
        return None;
    }
    // version, digestAlgorithms, encapContentInfo, then [0] IMPLICIT certificates.
    let (_, _, rest) = der(signed_data)?;
    let (_, _, rest) = der(rest)?;
    let (_, _, rest) = der(rest)?;
    let (tag, mut certificates, _) = der(rest)?;
    if tag != CONTEXT_0 {
        return Some(Vec::new());
    }
    let mut names = Vec::new();
    while !certificates.is_empty() {
        let (tag, certificate, next) = der(certificates)?;
        certificates = next;
        if tag != SEQUENCE {
            continue;
        }
        let (_, tbs, _) = der(certificate)?;
        // [0] version (optional), serialNumber, signature, issuer, validity, subject.
        let (tag, _, mut rest) = der(tbs)?;
        if tag == CONTEXT_0 {
            rest = der(rest)?.2;
        }
        for _ in 0..3 {
            rest = der(rest)?.2;
        }
        let (_, mut subject, _) = der(rest)?;
        let mut common_name = None;
        while !subject.is_empty() {
            let (tag, mut set, next) = der(subject)?;
            subject = next;
            if tag != SET {
                continue;
            }
            while !set.is_empty() {
                let (_, attribute, next) = der(set)?;
                set = next;
                let (_, oid, value) = der(attribute)?;
                if oid == COMMON_NAME {
                    let (_, text, _) = der(value)?;
                    common_name = Some(String::from_utf8_lossy(text).into_owned());
                }
            }
        }
        names.push(common_name.unwrap_or_else(|| String::from("(no common name)")));
    }
    Some(names)
}

/// Trap instructions in one code section. A number is reported only when the
/// instruction right before the trap loads a constant into the register the
/// kernel reads it from: `eax` on x86_64 (`bsd/dev/i386/systemcalls.c`), `x16`
/// on arm64 (`bsd/dev/arm/systemcalls.c`). Anything else is counted, not named.
fn scan_traps(arch: &str, code: &[u8], traps: &mut Traps) {
    if arch.starts_with("arm64") {
        const SVC_0X80: u32 = 0xd400_1001;
        let word = |index: usize| -> u32 {
            u32::from_le_bytes(code[index * 4..index * 4 + 4].try_into().unwrap())
        };
        for index in 0..code.len() / 4 {
            if word(index) != SVC_0X80 {
                continue;
            }
            let number = index.checked_sub(1).map(word).and_then(|before| {
                let imm = i64::from((before >> 5) & 0xffff);
                // movz x16/w16, #imm and movn x16/w16, #imm, shift 0.
                match before & 0xffe0_001f {
                    0xd280_0010 | 0x5280_0010 => Some(imm),
                    0x9280_0010 | 0x1280_0010 => Some(!imm),
                    _ => None,
                }
            });
            match number {
                Some(number) if number < 0 => {
                    traps.shown.insert(Trap {
                        class: "mach",
                        number: -number,
                    });
                }
                Some(number) => {
                    traps.shown.insert(Trap {
                        class: "unix",
                        number,
                    });
                }
                None => traps.unknown += 1,
            }
        }
    } else {
        // x86_64 code is not aligned, so only the exact shape of a stub is
        // taken as a trap: mov $imm32, %eax; [mov %rcx, %r10;] syscall.
        let mut at = 0usize;
        while at + 2 <= code.len() {
            if code[at] != 0x0f || code[at + 1] != 0x05 {
                at += 1;
                continue;
            }
            let mut before = at;
            if before >= 3 && code[before - 3..before] == [0x49, 0x89, 0xca] {
                before -= 3;
            }
            let number = if before >= 5 && code[before - 5] == 0xb8 {
                Some(u32::from_le_bytes(
                    code[before - 4..before].try_into().unwrap(),
                ))
            } else {
                None
            };
            let class = number.and_then(|n| match n >> 24 {
                1 => Some("mach"),
                2 => Some("unix"),
                3 => Some("machdep"),
                4 => Some("diag"),
                _ => None,
            });
            match (number, class) {
                (Some(number), Some(class)) => {
                    traps.shown.insert(Trap {
                        class,
                        number: i64::from(number & 0x00ff_ffff),
                    });
                }
                _ => traps.unknown += 1,
            }
            at += 2;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn leb128_reads_the_edges_and_refuses_what_does_not_fit() {
        let bytes = Bytes(&[0xe5, 0x8e, 0x26, 0x7f, 0x80, 0x7f]);
        let mut at = 0;
        assert_eq!(bytes.uleb(&mut at), Ok(624_485));
        assert_eq!(at, 3);
        assert_eq!(bytes.sleb(&mut at), Ok(-1));
        assert_eq!(bytes.sleb(&mut at), Ok(-128));
        let max = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01];
        assert_eq!(Bytes(&max).uleb(&mut 0), Ok(u64::MAX));
        let over = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x02];
        assert!(Bytes(&over).uleb(&mut 0).is_err());
        assert!(Bytes(&[0x80, 0x80]).uleb(&mut 0).is_err());
    }

    /// `_a` regular, `_ab` weak thread-local, `_c` re-exported as `_x` from ordinal 2.
    fn small_trie() -> Vec<u8> {
        let mut trie = vec![0x00, 0x01, b'_', 0x00, 5];
        // node 5: no terminal, two children.
        assert_eq!(trie.len(), 5);
        trie.extend_from_slice(&[0x00, 0x02, b'a', 0x00, 13, b'c', 0x00, 24]);
        // node 13: `_a`, regular at 0x10, one child `b`.
        assert_eq!(trie.len(), 13);
        trie.extend_from_slice(&[0x02, 0x00, 0x10, 0x01, b'b', 0x00, 20]);
        // node 20: `_ab`, weak thread-local.
        assert_eq!(trie.len(), 20);
        trie.extend_from_slice(&[0x02, 0x05, 0x20, 0x00]);
        // node 24: `_c`, re-export of `_x` from ordinal 2.
        assert_eq!(trie.len(), 24);
        trie.extend_from_slice(&[0x05, 0x08, 0x02, b'_', b'x', 0x00, 0x00]);
        trie
    }

    #[test]
    fn the_export_trie_gives_each_terminal_its_name_kind_and_target() {
        let exports = export_trie(Bytes(&small_trie())).unwrap();
        let names: Vec<&str> = exports.iter().map(|e| e.name.as_str()).collect();
        assert_eq!(names, ["_a", "_ab", "_c"]);
        assert_eq!(exports[0].kind, ExportKind::Regular);
        assert!(!exports[0].weak_definition);
        assert_eq!(exports[1].kind, ExportKind::ThreadLocal);
        assert!(exports[1].weak_definition);
        assert_eq!(exports[2].reexport, Some((2, String::from("_x"))));
    }

    #[test]
    fn a_trie_that_loops_or_runs_off_its_end_is_refused() {
        // The child of the root is the root.
        let looping = [0x00, 0x01, b'_', 0x00, 0x00];
        assert!(export_trie(Bytes(&looping)).unwrap_err().contains("twice"));
        let mut cut = small_trie();
        cut.truncate(22);
        assert!(export_trie(Bytes(&cut)).is_err());
        let outside = [0x00, 0x01, b'_', 0x00, 0x40];
        assert!(export_trie(Bytes(&outside)).is_err());
    }

    #[test]
    fn bind_opcodes_name_the_symbol_the_library_and_weakness() {
        let mut stream = vec![0x11, 0x40];
        stream.extend_from_slice(b"_puts\0");
        stream.extend_from_slice(&[0x51, 0x72, 0x08, 0x90]);
        // Ordinal by ULEB, weak import, bound twice.
        stream.extend_from_slice(&[0x20, 0x11, 0x41]);
        stream.extend_from_slice(b"_opt\0");
        stream.extend_from_slice(&[0x90, 0xa0, 0x08]);
        // Flat lookup.
        stream.extend_from_slice(&[0x3e, 0x40]);
        stream.extend_from_slice(b"_flat\0");
        stream.extend_from_slice(&[0x90, 0x00]);
        let mut imports = BTreeSet::new();
        bind_opcodes(Bytes(&stream), false, 17, &mut imports).unwrap();
        let got: Vec<(String, Source, bool)> = imports
            .into_iter()
            .map(|i| (i.name, i.source, i.weak))
            .collect();
        assert_eq!(
            got,
            [
                (String::from("_flat"), Source::FlatLookup, false),
                (String::from("_opt"), Source::Ordinal(17), true),
                (String::from("_puts"), Source::Ordinal(1), false),
            ]
        );
        assert!(bind_opcodes(Bytes(&[0x90]), false, 1, &mut BTreeSet::new()).is_err());
        assert!(bind_opcodes(Bytes(&[0xe0]), false, 1, &mut BTreeSet::new()).is_err());
    }

    #[test]
    fn a_library_ordinal_the_image_does_not_have_is_refused() {
        // SET_DYLIB_ORDINAL_ULEB `ordinal`, one symbol, DO_BIND.
        let bind = |ordinal: &[u8], dylibs: usize| {
            let mut stream = vec![0x20];
            stream.extend_from_slice(ordinal);
            stream.extend_from_slice(b"\x40_f\0\x90");
            let mut imports = BTreeSet::new();
            bind_opcodes(Bytes(&stream), false, dylibs, &mut imports)
                .map(|()| imports.into_iter().next().unwrap().source)
        };
        assert_eq!(bind(&[0x02], 2), Ok(Source::Ordinal(2)));
        assert!(bind(&[0x03], 2).unwrap_err().contains("too large"));
        // 0x1_0000_0000 is 0 in 32 bits, and u64::MAX is -1 when signed.
        let wraps = [0x80, 0x80, 0x80, 0x80, 0x10];
        assert!(bind(&wraps, 2).unwrap_err().contains("too large"));
        let max = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01];
        assert!(bind(&max, 2).unwrap_err().contains("too large"));
        assert_eq!(source_of(-3, 0), Ok(Source::WeakLookup));
        assert!(source_of(-4, 9).unwrap_err().contains("not defined"));
    }

    #[test]
    fn ordinals_past_127_are_libraries_and_not_special_lookups() {
        assert_eq!(chained_ordinal(0x80, 8), 128);
        assert_eq!(chained_ordinal(0xf0, 8), 240);
        assert_eq!(chained_ordinal(0xfe, 8), -2);
        assert_eq!(chained_ordinal(0xfff0, 16), 0xfff0);
        assert_eq!(chained_ordinal(0xfffd, 16), -3);
        assert_eq!(symbol_table_ordinal(0xfd00), 253);
        assert_eq!(symbol_table_ordinal(0xfe40), -2);
        assert_eq!(symbol_table_ordinal(0xff00), -1);
    }

    #[test]
    fn a_strong_definition_in_the_weak_stream_is_not_an_import() {
        let mut stream = vec![0x48];
        stream.extend_from_slice(b"_mine\0");
        stream.extend_from_slice(&[0x90, 0x40]);
        stream.extend_from_slice(b"_shared\0");
        stream.push(0x90);
        let mut imports = BTreeSet::new();
        bind_opcodes(Bytes(&stream), true, 0, &mut imports).unwrap();
        let got: Vec<Import> = imports.into_iter().collect();
        assert_eq!(got.len(), 1);
        assert_eq!(got[0].name, "_shared");
        assert_eq!(got[0].source, Source::WeakLookup);
    }

    #[test]
    fn traps_are_named_only_with_a_constant_beside_them() {
        let mut traps = Traps::default();
        // mov $0x2000004, %eax; mov %rcx, %r10; syscall -- then a bare syscall.
        let x86 = [
            0xb8, 0x04, 0x00, 0x00, 0x02, 0x49, 0x89, 0xca, 0x0f, 0x05, 0x90, 0x0f, 0x05,
        ];
        scan_traps("x86_64", &x86, &mut traps);
        assert_eq!(
            traps.shown.iter().collect::<Vec<_>>(),
            [&Trap {
                class: "unix",
                number: 4
            }]
        );
        assert_eq!(traps.unknown, 1);

        let mut traps = Traps::default();
        let mut arm = Vec::new();
        // mov x16, #4; svc #0x80; movn x16, #30 (-31); svc #0x80; nop; svc #0x80.
        for word in [
            0xd280_0090u32,
            0xd400_1001,
            0x9280_03d0,
            0xd400_1001,
            0xd503_201f,
            0xd400_1001,
        ] {
            arm.extend_from_slice(&word.to_le_bytes());
        }
        scan_traps("arm64", &arm, &mut traps);
        let shown: Vec<(&str, i64)> = traps.shown.iter().map(|t| (t.class, t.number)).collect();
        assert_eq!(shown, [("mach", 31), ("unix", 4)]);
        assert_eq!(traps.unknown, 1);
    }

    #[test]
    fn entitlement_keys_are_the_top_level_ones() {
        let xml = b"<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>\
            <key>a.b</key><true/>\
            <key>list</key><array><dict><key>inner</key><false/></dict></array>\
            <key>c</key><string>x</string></dict></plist>";
        assert_eq!(entitlement_keys(xml).unwrap(), ["a.b", "list", "c"]);
    }

    fn tlv(tag: u8, parts: &[&[u8]]) -> Vec<u8> {
        let body: Vec<u8> = parts.concat();
        let mut out = vec![tag];
        if body.len() < 0x80 {
            out.push(body.len() as u8);
        } else {
            out.extend_from_slice(&[0x82, (body.len() >> 8) as u8, body.len() as u8]);
        }
        out.extend_from_slice(&body);
        out
    }

    #[test]
    fn the_certificates_of_a_cms_signature_give_their_common_names() {
        let name = |cn: &str| {
            let org = tlv(
                0x31,
                &[&tlv(
                    0x30,
                    &[&tlv(0x06, &[&[0x55, 0x04, 0x0a]]), &tlv(0x0c, &[b"Org"])],
                )],
            );
            let common = tlv(
                0x31,
                &[&tlv(
                    0x30,
                    &[
                        &tlv(0x06, &[&[0x55, 0x04, 0x03]]),
                        &tlv(0x0c, &[cn.as_bytes()]),
                    ],
                )],
            );
            tlv(0x30, &[&org, &common])
        };
        let certificate = |subject: &str, versioned: bool| {
            let version = tlv(0xa0, &[&tlv(0x02, &[&[2]])]);
            let mut fields: Vec<Vec<u8>> = Vec::new();
            if versioned {
                fields.push(version);
            }
            fields.push(tlv(0x02, &[&[1]]));
            fields.push(tlv(0x30, &[]));
            fields.push(name("Issuer"));
            fields.push(tlv(0x30, &[]));
            fields.push(name(subject));
            let parts: Vec<&[u8]> = fields.iter().map(Vec::as_slice).collect();
            tlv(
                0x30,
                &[&tlv(0x30, &parts), &tlv(0x30, &[]), &tlv(0x03, &[&[0]])],
            )
        };
        let signed_data = tlv(
            0x30,
            &[
                &tlv(0x02, &[&[1]]),
                &tlv(0x31, &[]),
                &tlv(0x30, &[&tlv(0x06, &[&[0x2a]])]),
                &tlv(
                    0xa0,
                    &[
                        &certificate("Leaf Signer", true),
                        &certificate("Root", false),
                    ],
                ),
                &tlv(0x31, &[]),
            ],
        );
        let cms = tlv(0x30, &[&tlv(0x06, &[&[0x2a]]), &tlv(0xa0, &[&signed_data])]);
        assert_eq!(cms_subjects(&cms).unwrap(), ["Leaf Signer", "Root"]);
        assert_eq!(cms_subjects(&cms[..cms.len() - 9]), None);
    }

    #[test]
    fn what_is_not_a_mach_o_file_is_refused_with_the_reason() {
        assert!(read(b"\x7fELF\x02\x01\x01\0")
            .unwrap_err()
            .contains("not a Mach-O"));
        assert!(read(&[0xcf, 0xfa]).unwrap_err().contains("shorter"));
        // A Java class file: the universal magic, then a version.
        let class = [0xca, 0xfe, 0xba, 0xbe, 0x00, 0x00, 0x00, 0x34];
        assert!(read(&class).unwrap_err().contains("not a universal"));
        let mut thirty_two = vec![0xce, 0xfa, 0xed, 0xfe];
        thirty_two.resize(32, 0);
        assert!(read(&thirty_two).unwrap_err().contains("32-bit"));
        // A 64-bit header whose commands run past the end.
        let mut header = vec![0xcf, 0xfa, 0xed, 0xfe, 0x07, 0x00, 0x00, 0x01];
        header.resize(32, 0);
        header[16] = 1;
        header[20] = 0x40;
        assert!(read(&header).unwrap_err().contains("past the end"));
    }
}
