// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The S02 Mach-O assertion, run by `forge build` after every Darwin-target link:
//! the output is a 64-bit Mach-O of the target's CPU and the file type its kind
//! links to, and carries `LC_BUILD_VERSION` with platform 1 (macOS, ADR-02) and
//! the deployment version as minos (ADR-01). Kernel and kext outputs are held
//! to the magic, CPU and file type only. Anything else is `E-FORMAT`.

use crate::flags::DEPLOYMENT;
use std::io::Read;
use std::path::Path;
use std::process::Command;

pub struct Expect {
    /// llvm-objdump's spelling: `X86_64`, `ARM64`.
    pub cpu: &'static str,
    /// llvm-objdump's spelling, without `MH_`: `DYLIB`, `EXECUTE`, ...
    pub filetype: &'static str,
    /// Whether `LC_BUILD_VERSION` is required.
    pub build_version: bool,
    /// A `dynamic-linker` output must also be a valid MH_DYLINKER for dyld
    /// (ADR-133): LC_ID_DYLINKER `/usr/lib/dyld`, entry `__dyld_start`, no
    /// LC_LOAD_DYLIB and no undefined symbols.
    pub dylinker: bool,
}

/// The file type a link of `kind` produces (ADR-04, the flag table's link
/// commands), or None for a kind that is not a Mach-O link.
pub fn filetype(kind: &str) -> Option<&'static str> {
    Some(match kind {
        "dylib" | "framework" => "DYLIB",
        "dynamic-linker" => "DYLINKER",
        "executable" | "app" | "test-kernel" => "EXECUTE",
        "bundle" | "plugin" | "xpc-service" | "dext" => "BUNDLE",
        "kext" => "KEXT_BUNDLE",
        _ => return None,
    })
}

pub fn cpu(arch: &str) -> Option<&'static str> {
    match arch {
        "x86_64" => Some("X86_64"),
        "arm64" => Some("ARM64"),
        _ => None,
    }
}

/// A library, or the dynamic linker, that a file asks for by its install name.
#[derive(Debug, Clone, PartialEq)]
pub struct Load {
    pub name: String,
    /// The file works without it (`LC_LOAD_WEAK_DYLIB`).
    pub weak: bool,
}

const LC_LOAD_DYLIB: u32 = 0xc;
const LC_LOAD_DYLINKER: u32 = 0xe;
const LC_LOAD_WEAK_DYLIB: u32 = 0x8000_0018;
const LC_REEXPORT_DYLIB: u32 = 0x8000_001f;
const LC_LOAD_UPWARD_DYLIB: u32 = 0x8000_0023;

/// What the load commands of a 64-bit little-endian Mach-O file ask dyld to load.
pub fn loads(path: &Path) -> Result<Vec<Load>, String> {
    let data = std::fs::read(path).map_err(|e| format!("error: read {}: {e}", path.display()))?;
    loads_of(&data).map_err(|e| format!("error: E-FORMAT: {}: {e}", path.display()))
}

/// A Mach-O image in a file: its CPU type and where it lies.
pub type Slice = (u32, std::ops::Range<usize>);

/// The 64-bit little-endian Mach-O images of a file, each with its CPU type and
/// where it lies: the whole of a thin file, or the slices of a universal one
/// (`mach-o/fat.h`: big-endian, `fat_arch` of 20 bytes or `fat_arch_64` of 32).
/// `None` for a file that is neither. A universal file whose table or slices do
/// not fit it, or that holds a slice of another form, is an error.
pub fn slices(data: &[u8]) -> Result<Option<Vec<Slice>>, String> {
    // A Java class file starts with the same four bytes and then its version,
    // 45 or more; no universal file holds that many slices.
    const MOST_SLICES: usize = 16;
    let le = |at: usize| -> Option<u32> {
        let bytes = data.get(at..at.checked_add(4)?)?;
        Some(u32::from_le_bytes(bytes.try_into().ok()?))
    };
    let be = |at: usize| le(at).map(u32::swap_bytes);
    if le(0) == Some(0xfeed_facf) && data.len() >= 32 {
        return Ok(Some(vec![(le(4).unwrap_or(0), 0..data.len())]));
    }
    let wide = match be(0) {
        Some(0xcafe_babe) => false,
        Some(0xcafe_babf) => true,
        _ => return Ok(None),
    };
    let count = be(4).unwrap_or(0) as usize;
    if count == 0 || count > MOST_SLICES {
        return Ok(None);
    }
    let mut found = Vec::new();
    for index in 0..count {
        let at = 8 + index * if wide { 32 } else { 20 };
        let short = "the table of a universal file runs past its end";
        let cpu = be(at).ok_or(short)?;
        let (offset, size) = if wide {
            let wide_at = |at: usize| -> Option<u64> {
                Some(u64::from(be(at)?) << 32 | u64::from(be(at + 4)?))
            };
            (
                wide_at(at + 8).ok_or(short)?,
                wide_at(at + 16).ok_or(short)?,
            )
        } else {
            (
                u64::from(be(at + 8).ok_or(short)?),
                u64::from(be(at + 12).ok_or(short)?),
            )
        };
        let end = offset
            .checked_add(size)
            .filter(|&end| end <= data.len() as u64)
            .ok_or("a slice of a universal file lies outside it")?;
        let range = offset as usize..end as usize;
        if le(range.start) != Some(0xfeed_facf) || range.len() < 32 {
            return Err(format!(
                "the slice for cpu type {cpu:#x} is not a 64-bit Mach-O image"
            ));
        }
        found.push((cpu, range));
    }
    Ok(Some(found))
}

fn loads_of(data: &[u8]) -> Result<Vec<Load>, String> {
    const HEADER: usize = 32;
    let word = |at: usize| -> Option<u32> {
        let bytes = data.get(at..at.checked_add(4)?)?;
        Some(u32::from_le_bytes(bytes.try_into().ok()?))
    };
    if word(0) != Some(0xfeed_facf) || data.len() < HEADER {
        return Err(String::from("is not a 64-bit Mach-O file"));
    }
    let count = word(16).unwrap_or(0);
    let end = word(20)
        .map(|size| HEADER + size as usize)
        .filter(|&end| end <= data.len())
        .ok_or("its load commands run past the end of the file")?;
    let mut found = Vec::new();
    let mut at = HEADER;
    for _ in 0..count {
        let size = word(at + 4).unwrap_or(0) as usize;
        if size < 8 || at + size > end {
            return Err(String::from("a load command has a bad cmdsize"));
        }
        let command = word(at).unwrap_or(0);
        if matches!(
            command,
            LC_LOAD_DYLIB
                | LC_LOAD_DYLINKER
                | LC_LOAD_WEAK_DYLIB
                | LC_REEXPORT_DYLIB
                | LC_LOAD_UPWARD_DYLIB
        ) {
            // The name's offset is the first field of either command.
            let start = word(at + 8).unwrap_or(0) as usize;
            let name = data[at..at + size]
                .get(start..)
                .filter(|_| start >= 12)
                .and_then(|text| text.split(|&b| b == 0).next())
                .and_then(|text| std::str::from_utf8(text).ok())
                .filter(|text| !text.is_empty())
                .ok_or("a load command has no name")?;
            found.push(Load {
                name: name.to_string(),
                weak: command == LC_LOAD_WEAK_DYLIB,
            });
        }
        at += size;
    }
    Ok(found)
}

pub fn check(path: &Path, expect: &Expect) -> Result<(), String> {
    let fail = |why: String| format!("error: E-FORMAT: {}: {why}", path.display());
    let mut magic = [0u8; 4];
    std::fs::File::open(path)
        .and_then(|mut f| f.read_exact(&mut magic))
        .map_err(|e| fail(format!("cannot read the header: {e}")))?;
    // For a universal file llvm-objdump prints the headers of the slice for
    // the host's architecture, so its text would pass a fat file holding a
    // right slice; the magic tells.
    match &magic {
        b"\x7fELF" => return Err(fail(String::from("is ELF, not Mach-O"))),
        [b'M', b'Z', ..] => return Err(fail(String::from("is PE, not Mach-O"))),
        [0xca, 0xfe, 0xba, 0xbe | 0xbf] | [0xbe | 0xbf, 0xba, 0xfe, 0xca] => {
            return Err(fail(String::from(
                "is a universal (fat) file, expected MH_MAGIC_64",
            )))
        }
        _ => {}
    }
    let out = Command::new("llvm-objdump")
        .args(["--macho", "--private-headers", "--syms"])
        .arg(path)
        .output()
        .map_err(|e| fail(format!("cannot run llvm-objdump: {e}")))?;
    // llvm-objdump exits 0 for a file that is not Mach-O, so the verdict comes
    // from what it printed.
    let mut text = String::from_utf8_lossy(&out.stdout).into_owned();
    text.push_str(&String::from_utf8_lossy(&out.stderr));
    judge(&text, expect).map_err(fail)
}

fn judge(headers: &str, expect: &Expect) -> Result<(), String> {
    let mut lines = headers.lines();
    if !lines.any(|l| l == "Mach header") {
        let said = headers.lines().last().unwrap_or_default();
        return Err(format!("not a Mach-O file: {said}"));
    }
    // The row under the column names: magic cputype cpusubtype caps filetype ...
    let row: Vec<&str> = lines
        .nth(1)
        .unwrap_or_default()
        .split_whitespace()
        .collect();
    let field = |i: usize| row.get(i).copied().unwrap_or("none");
    if field(0) != "MH_MAGIC_64" {
        return Err(format!("magic is {}, expected MH_MAGIC_64", field(0)));
    }
    if field(1) != expect.cpu {
        return Err(format!("cputype is {}, expected {}", field(1), expect.cpu));
    }
    if field(4) != expect.filetype {
        return Err(format!(
            "filetype is MH_{}, expected MH_{}",
            field(4),
            expect.filetype
        ));
    }
    if !expect.build_version {
        return Ok(());
    }
    let command: Vec<&str> = headers
        .lines()
        .skip_while(|l| l.trim() != "cmd LC_BUILD_VERSION")
        .take_while(|l| !l.starts_with("Load command"))
        .collect();
    if command.is_empty() {
        return Err(String::from("no LC_BUILD_VERSION"));
    }
    let value = |key: &str| {
        command
            .iter()
            .find_map(|l| l.trim().strip_prefix(key)?.strip_prefix(' ').map(str::trim))
            .unwrap_or("none")
    };
    if value("platform") != "macos" {
        return Err(format!(
            "LC_BUILD_VERSION platform is {}, expected macos",
            value("platform")
        ));
    }
    if value("minos") != DEPLOYMENT {
        return Err(format!(
            "LC_BUILD_VERSION minos is {}, expected {DEPLOYMENT}",
            value("minos")
        ));
    }
    if expect.dylinker {
        judge_dylinker(headers, &row)?;
    }
    Ok(())
}

fn command_block<'a>(headers: &'a str, cmd: &str) -> Vec<&'a str> {
    headers
        .lines()
        .skip_while(|l| l.trim() != cmd)
        .skip(1)
        .take_while(|l| !l.starts_with("Load command"))
        .collect()
}

fn judge_dylinker(headers: &str, row: &[&str]) -> Result<(), String> {
    let id = command_block(headers, "cmd LC_ID_DYLINKER");
    if id.is_empty() {
        return Err(String::from("no LC_ID_DYLINKER"));
    }
    let name = id
        .iter()
        .find_map(|l| l.trim().strip_prefix("name "))
        .unwrap_or("none");
    if name.split_whitespace().next().unwrap_or("none") != "/usr/lib/dyld" {
        return Err(format!(
            "LC_ID_DYLINKER name is {name}, expected /usr/lib/dyld"
        ));
    }
    if let Some(cmd) = headers
        .lines()
        .map(str::trim)
        .find(|l| *l == "cmd LC_LOAD_DYLIB" || *l == "cmd LC_LOAD_WEAK_DYLIB")
    {
        return Err(format!(
            "{cmd} is present, a dynamic linker has no dependencies"
        ));
    }
    if !row.contains(&"NOUNDEFS") {
        return Err(String::from("Mach header flags lack NOUNDEFS"));
    }
    let symtab = command_block(headers, "cmd LC_DYSYMTAB");
    if symtab.is_empty() {
        return Err(String::from("no LC_DYSYMTAB"));
    }
    let nundefsym = symtab
        .iter()
        .find_map(|l| l.trim().strip_prefix("nundefsym "))
        .unwrap_or("none");
    if nundefsym != "0" {
        return Err(format!("LC_DYSYMTAB nundefsym is {nundefsym}, expected 0"));
    }
    let hex = |s: &str| u64::from_str_radix(s.trim_start_matches("0x"), 16).ok();
    let entry_addr = headers
        .lines()
        .find(|l| l.split_whitespace().last() == Some("__dyld_start"))
        .and_then(|l| l.split_whitespace().next())
        .and_then(hex)
        .ok_or_else(|| String::from("no __dyld_start symbol"))?;
    let thread = command_block(headers, "cmd LC_UNIXTHREAD");
    if thread.is_empty() {
        return Err(String::from("no LC_UNIXTHREAD"));
    }
    let rip = thread
        .iter()
        .flat_map(|l| {
            l.split_whitespace()
                .collect::<Vec<_>>()
                .windows(2)
                .map(|w| (w[0], w[1]))
                .collect::<Vec<_>>()
        })
        .find(|(k, _)| *k == "rip" || *k == "pc")
        .and_then(|(_, v)| hex(v));
    match rip {
        Some(addr) if addr == entry_addr => Ok(()),
        Some(addr) => Err(format!(
            "LC_UNIXTHREAD entry is {addr:#x}, __dyld_start is {entry_addr:#x}"
        )),
        None => Err(String::from("LC_UNIXTHREAD has no rip or pc")),
    }
}

const MH_MAGIC_64: u32 = 0xFEED_FACF;
const MH_DYLIB_STUB: u32 = 0x9;
const MH_NO_REEXPORTED_DYLIBS: u32 = 0x0010_0000;
const LC_SYMTAB: u32 = 0x2;
const LC_DYSYMTAB: u32 = 0xB;
const LC_DYLD_INFO_ONLY: u32 = 0x8000_0022;
const LC_ID_DYLIB: u32 = 0xD;
const LC_SEGMENT_64: u32 = 0x19;
const LC_BUILD_VERSION: u32 = 0x32;

/// A Mach-O `MH_DYLIB_STUB` built from a hand-written TBD text stub: its
/// install name, versions and exported names in the form Apple's ld64 and
/// ld64.lld read without TAPI support (ADR-133). The names are in both the
/// symbol table and an export trie (`LC_DYLD_INFO_ONLY`), which ld64.lld
/// requires for arm64. It carries no code — each symbol gets one `ret` so
/// `__text` is non-empty — and is only ever a link input; the dylib that
/// loads at runtime is the real one.
pub fn stub_dylib(tbd: &str, arch: &str) -> Result<Vec<u8>, String> {
    let fail = |why: String| format!("error: E-STUB: {why}");
    let (cputype, cpusubtype, ret): (u32, u32, [u8; 4]) = match arch {
        "x86_64" => (0x0100_0007, 3, [0x90, 0x90, 0x90, 0xC3]),
        "arm64" => (0x0100_000C, 0, [0xC0, 0x03, 0x5F, 0xD6]),
        _ => return Err(fail(format!("no stub dylib for arch '{arch}'"))),
    };
    let field = |key: &str| -> Option<String> {
        tbd.lines().find_map(|l| {
            let rest = l
                .trim()
                .strip_prefix(key)?
                .trim_start()
                .strip_prefix(':')?
                .trim();
            Some(rest.trim_matches('\'').to_string())
        })
    };
    let install =
        field("install-name").ok_or_else(|| fail(String::from("no install-name field")))?;
    let version = |key: &str| -> u32 {
        let Some(v) = field(key) else {
            return 0x0001_0000;
        };
        let mut p = v.split('.').map(|n| n.parse::<u32>().unwrap_or(0));
        (p.next().unwrap_or(0).min(0xFFFF) << 16)
            | (p.next().unwrap_or(0).min(0xFF) << 8)
            | p.next().unwrap_or(0).min(0xFF)
    };
    let (current, compat) = (version("current-version"), version("compatibility-version"));
    let symbols = tbd_symbols(tbd, arch);
    if symbols.is_empty() {
        return Err(fail(format!("{install} exports no symbols")));
    }

    let mut deploy = DEPLOYMENT.split('.').map(|n| n.parse::<u32>().unwrap_or(0));
    let minos = (deploy.next().unwrap_or(0) << 16)
        | (deploy.next().unwrap_or(0) << 8)
        | deploy.next().unwrap_or(0);

    let n = symbols.len() as u32;
    let text_off: u32 = 0x1000;
    let text_size = n * 4;
    let linkedit_off = (text_off + text_size + 0xFFF) & !0xFFF;
    let name_len = install.len() as u32 + 1;
    let id_cmd = 24 + name_len.div_ceil(8) * 8;
    let cmds_size = (72 + 80) + 72 + id_cmd + 24 + 24 + 80 + 48;

    let mut strings: Vec<u8> = vec![0];
    let mut nl: Vec<u8> = Vec::new();
    for (i, sym) in symbols.iter().enumerate() {
        nl.extend_from_slice(&(strings.len() as u32).to_le_bytes());
        nl.push(0x0F); // N_EXT | N_SECT
        nl.push(1); // __TEXT,__text
        nl.extend_from_slice(&0u16.to_le_bytes());
        nl.extend_from_slice(&((text_off + 4 * i as u32) as u64).to_le_bytes());
        strings.extend_from_slice(sym.as_bytes());
        strings.push(0);
    }
    let exports: Vec<(String, u32)> = symbols
        .iter()
        .enumerate()
        .map(|(i, sym)| (sym.clone(), text_off + 4 * i as u32))
        .collect();
    let trie = export_trie(&exports);
    let trie_off = nl.len() as u32 + strings.len() as u32;
    let linkedit_size = trie_off + trie.len() as u32;
    let linkedit_vm = (linkedit_size + 0xFFF) & !0xFFF;

    let mut out: Vec<u8> = Vec::new();
    let u32s = |out: &mut Vec<u8>, v: &[u32]| {
        for x in v {
            out.extend_from_slice(&x.to_le_bytes());
        }
    };
    // mach_header_64
    u32s(
        &mut out,
        &[
            MH_MAGIC_64,
            cputype,
            cpusubtype,
            MH_DYLIB_STUB,
            7,
            cmds_size,
            MH_NO_REEXPORTED_DYLIBS,
            0,
        ],
    );
    // LC_SEGMENT_64 __TEXT with __text
    u32s(&mut out, &[LC_SEGMENT_64, 152]);
    out.extend_from_slice(&pad16("__TEXT"));
    out.extend_from_slice(&0u64.to_le_bytes());
    out.extend_from_slice(&(linkedit_off as u64).to_le_bytes());
    out.extend_from_slice(&0u64.to_le_bytes());
    out.extend_from_slice(&(linkedit_off as u64).to_le_bytes());
    u32s(&mut out, &[5, 5, 1, 0]);
    out.extend_from_slice(&pad16("__text"));
    out.extend_from_slice(&pad16("__TEXT"));
    out.extend_from_slice(&(text_off as u64).to_le_bytes());
    out.extend_from_slice(&(text_size as u64).to_le_bytes());
    u32s(&mut out, &[text_off, 2, 0, 0, 0x8000_0400, 0, 0, 0]);
    // LC_SEGMENT_64 __LINKEDIT
    u32s(&mut out, &[LC_SEGMENT_64, 72]);
    out.extend_from_slice(&pad16("__LINKEDIT"));
    out.extend_from_slice(&(linkedit_off as u64).to_le_bytes());
    out.extend_from_slice(&(linkedit_vm as u64).to_le_bytes());
    out.extend_from_slice(&(linkedit_off as u64).to_le_bytes());
    out.extend_from_slice(&(linkedit_size as u64).to_le_bytes());
    u32s(&mut out, &[1, 1, 0, 0]);
    // LC_ID_DYLIB
    let id_start = out.len();
    u32s(&mut out, &[LC_ID_DYLIB, id_cmd, 24, 0, current, compat]);
    out.extend_from_slice(install.as_bytes());
    out.push(0);
    out.resize(id_start + id_cmd as usize, 0);
    // LC_BUILD_VERSION
    u32s(&mut out, &[LC_BUILD_VERSION, 24, 1, minos, minos, 0]);
    // LC_SYMTAB
    let symoff = linkedit_off;
    let stroff = linkedit_off + nl.len() as u32;
    u32s(
        &mut out,
        &[LC_SYMTAB, 24, symoff, n, stroff, strings.len() as u32],
    );
    // LC_DYSYMTAB
    u32s(
        &mut out,
        &[
            LC_DYSYMTAB,
            80,
            0,
            0,
            0,
            n,
            n,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
        ],
    );
    // LC_DYLD_INFO_ONLY: only the export trie is filled in.
    u32s(
        &mut out,
        &[
            LC_DYLD_INFO_ONLY,
            48,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            linkedit_off + trie_off,
            trie.len() as u32,
        ],
    );
    out.resize(text_off as usize, 0);
    for _ in 0..n {
        out.extend_from_slice(&ret);
    }
    out.resize(linkedit_off as usize, 0);
    out.extend_from_slice(&nl);
    out.extend_from_slice(&strings);
    out.extend_from_slice(&trie);
    Ok(out)
}

fn uleb(out: &mut Vec<u8>, mut value: u64) {
    loop {
        let mut byte = (value & 0x7F) as u8;
        value >>= 7;
        if value != 0 {
            byte |= 0x80;
        }
        out.push(byte);
        if value == 0 {
            break;
        }
    }
}

fn uleb_len(mut value: u64) -> usize {
    let mut n = 1;
    while value >= 0x80 {
        value >>= 7;
        n += 1;
    }
    n
}

/// The export trie for `symbols` (name, address): each symbol is a regular
/// export (flags 0). Child offsets are from the start of the trie.
fn export_trie(symbols: &[(String, u32)]) -> Vec<u8> {
    struct Node {
        children: Vec<(u8, usize)>,
        terminal: Option<u32>,
    }
    let mut nodes = vec![Node {
        children: Vec::new(),
        terminal: None,
    }];
    for (name, addr) in symbols {
        let mut cur = 0usize;
        for b in name.bytes() {
            if let Some((_, n)) = nodes[cur].children.iter().find(|(c, _)| *c == b) {
                cur = *n;
            } else {
                nodes.push(Node {
                    children: Vec::new(),
                    terminal: None,
                });
                let n = nodes.len() - 1;
                nodes[cur].children.push((b, n));
                cur = n;
            }
        }
        nodes[cur].terminal = Some(*addr);
    }
    for node in nodes.iter_mut() {
        node.children.sort_by_key(|(c, _)| *c);
    }
    let mut offs: Vec<usize> = (0..nodes.len()).map(|i| i * 64).collect();
    let mut sizes = vec![0usize; nodes.len()];
    for _ in 0..64 {
        for (i, node) in nodes.iter().enumerate() {
            let term = match node.terminal {
                Some(a) => 1 + uleb_len(a as u64),
                None => 0,
            };
            let mut size = uleb_len(term as u64) + term + uleb_len(node.children.len() as u64);
            for (_, child) in &node.children {
                size += 2 + uleb_len(offs[*child] as u64);
            }
            sizes[i] = size;
        }
        let mut next = vec![0usize; nodes.len()];
        let mut pos = 0usize;
        for i in 0..nodes.len() {
            next[i] = pos;
            pos += sizes[i];
        }
        if next == offs {
            break;
        }
        offs = next;
    }
    let mut out = Vec::new();
    for (i, node) in nodes.iter().enumerate() {
        let mut term = Vec::new();
        if let Some(addr) = node.terminal {
            uleb(&mut term, 0);
            uleb(&mut term, addr as u64);
        }
        uleb(&mut out, term.len() as u64);
        out.extend_from_slice(&term);
        uleb(&mut out, node.children.len() as u64);
        for (c, child) in &node.children {
            out.push(*c);
            out.push(0);
            uleb(&mut out, offs[*child] as u64);
        }
        debug_assert_eq!(out.len(), offs[i] + sizes[i]);
    }
    out
}

fn pad16(name: &str) -> [u8; 16] {
    let mut b = [0u8; 16];
    b[..name.len()].copy_from_slice(name.as_bytes());
    b
}

/// The names one architecture has in a TBD file, in order: those of every
/// `symbols: [ ... ]` list, less the lists whose group's `targets:` leave the
/// architecture out.
fn tbd_symbols(tbd: &str, arch: &str) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    let mut lines = tbd.lines();
    let mut applies = true;
    while let Some(line) = lines.next() {
        let line = line.trim();
        let line = line.strip_prefix("- ").unwrap_or(line).trim_start();
        let (is_targets, rest) =
            match (line.strip_prefix("targets:"), line.strip_prefix("symbols:")) {
                (Some(rest), _) => (true, rest),
                (_, Some(rest)) => (false, rest),
                _ => continue,
            };
        let items = tbd_list(rest, &mut lines);
        if is_targets {
            applies = items
                .iter()
                .any(|t| t.split_once('-').map_or(t.as_str(), |(a, _)| a) == arch);
        } else if applies {
            for name in items {
                if !out.contains(&name) {
                    out.push(name);
                }
            }
        }
    }
    out
}

/// The items of a `[ ... ]` list that starts in `first` and may run on.
fn tbd_list<'a>(first: &str, lines: &mut impl Iterator<Item = &'a str>) -> Vec<String> {
    let mut text = first.to_string();
    while !text.contains(']') {
        match lines.next() {
            Some(next) => {
                text.push(' ');
                text.push_str(next);
            }
            None => break,
        }
    }
    let inner = text.split_once('[').map(|(_, r)| r).unwrap_or(&text);
    let inner = inner.split_once(']').map(|(l, _)| l).unwrap_or(inner);
    inner
        .split(',')
        .map(|item| item.trim().trim_matches('\'').trim_matches('"').to_string())
        .filter(|item| !item.is_empty())
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// What llvm-objdump 18 prints for an x86_64 dylib ld64.lld linked with
    /// `-platform_version macos 26.5 26.5`, trimmed to the parts judged.
    const DYLIB: &str = "libh.dylib:
Mach header
      magic cputype cpusubtype  caps    filetype ncmds sizeofcmds      flags
MH_MAGIC_64  X86_64        ALL  0x00       DYLIB    10        512   NOUNDEFS DYLDLINK TWOLEVEL
Load command 0
      cmd LC_SEGMENT_64
  cmdsize 152
Load command 9
       cmd LC_BUILD_VERSION
   cmdsize 32
  platform macos
       sdk 26.5
     minos 26.5
    ntools 1
      tool lld
";

    const X86_DYLIB: Expect = Expect {
        cpu: "X86_64",
        filetype: "DYLIB",
        build_version: true,
        dylinker: false,
    };

    /// What llvm-objdump 21 prints for an x86_64 MH_DYLINKER ld64 957.1 linked
    /// with `-dylinker -dylinker_install_name /usr/lib/dyld -e __dyld_start`.
    const DYLINKER: &str = "SYMBOL TABLE:
0000000000001001 l     F __TEXT,__text .hidden _foo
0000000000001000 g     F __TEXT,__text __dyld_start
Mach header
      magic cputype cpusubtype  caps    filetype ncmds sizeofcmds      flags
MH_MAGIC_64  X86_64        ALL  0x00    DYLINKER    14        776   NOUNDEFS DYLDLINK TWOLEVEL
Load command 0
      cmd LC_SEGMENT_64
  cmdsize 232
Load command 5
          cmd LC_ID_DYLINKER
      cmdsize 32
         name /usr/lib/dyld (offset 12)
Load command 7
            cmd LC_DYSYMTAB
        cmdsize 80
     nundefsym 0
Load command 9
       cmd LC_BUILD_VERSION
   cmdsize 32
  platform macos
       sdk 26.5
     minos 26.5
Load command 11
        cmd LC_UNIXTHREAD
    cmdsize 184
     flavor x86_THREAD_STATE64
      count x86_THREAD_STATE64_COUNT
       rip 0x0000000000001000   rflags 0x0000000000000000
";

    const DYLINKER_EXPECT: Expect = Expect {
        cpu: "X86_64",
        filetype: "DYLINKER",
        build_version: true,
        dylinker: true,
    };

    fn with_commands(commands: &[(u32, &str)]) -> Vec<u8> {
        let mut body = Vec::new();
        for (command, name) in commands {
            let size = (24 + name.len() + 1).next_multiple_of(8);
            let start = body.len();
            for word in [*command, size as u32, 24] {
                body.extend_from_slice(&word.to_le_bytes());
            }
            body.resize(start + 24, 0);
            body.extend_from_slice(name.as_bytes());
            body.resize(start + size, 0);
        }
        let mut data = vec![0u8; 32];
        data[0..4].copy_from_slice(&0xfeed_facf_u32.to_le_bytes());
        data[16..20].copy_from_slice(&(commands.len() as u32).to_le_bytes());
        data[20..24].copy_from_slice(&(body.len() as u32).to_le_bytes());
        data.extend(body);
        data
    }

    #[test]
    fn the_loads_of_a_file_are_read() {
        let data = with_commands(&[
            (0xd, "/usr/lib/itself"),
            (LC_LOAD_DYLINKER, "/usr/lib/dyld"),
            (LC_LOAD_DYLIB, "/usr/lib/libSystem.B.dylib"),
            (LC_LOAD_WEAK_DYLIB, "/usr/lib/weak"),
            (LC_REEXPORT_DYLIB, "/a"),
            (LC_LOAD_UPWARD_DYLIB, "/b"),
        ]);
        let found = loads_of(&data).expect("reads");
        let names: Vec<&str> = found.iter().map(|l| l.name.as_str()).collect();
        assert_eq!(
            names,
            [
                "/usr/lib/dyld",
                "/usr/lib/libSystem.B.dylib",
                "/usr/lib/weak",
                "/a",
                "/b"
            ]
        );
        assert_eq!(found.iter().filter(|l| l.weak).count(), 1);
    }

    #[test]
    fn a_damaged_file_has_no_loads() {
        let good = with_commands(&[(LC_LOAD_DYLIB, "/usr/lib/x")]);
        assert!(loads_of(&good).is_ok());
        assert!(loads_of(&good[..good.len() - 1]).is_err());
        assert!(loads_of(&good[..20]).is_err());
        assert!(loads_of(b"\x7fELF").is_err());
        for (at, value) in [(36, 4u32), (36, 4096), (40, 8), (40, 4096), (16, 2)] {
            let mut bad = good.clone();
            bad[at..at + 4].copy_from_slice(&value.to_le_bytes());
            assert!(loads_of(&bad).is_err(), "{value} at {at}");
        }
    }

    #[test]
    fn a_dynamic_linker_for_the_target_passes() {
        assert_eq!(judge(DYLINKER, &DYLINKER_EXPECT), Ok(()));
        let arm = DYLINKER.replace("X86_64", "ARM64").replace(
            "     flavor x86_THREAD_STATE64\n      count x86_THREAD_STATE64_COUNT\n       rip 0x0000000000001000   rflags 0x0000000000000000",
            "     flavor ARM_THREAD_STATE64\n      count ARM_THREAD_STATE64_COUNT\n      pc 0x0000000000001000",
        );
        let expect = Expect {
            cpu: "ARM64",
            ..DYLINKER_EXPECT
        };
        assert_eq!(judge(&arm, &expect), Ok(()));
    }

    #[test]
    fn a_dynamic_linker_refuses_an_execute_file_and_bad_identities() {
        let exe = DYLINKER.replace("DYLINKER    14", "EXECUTE    14");
        assert!(judge(&exe, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("MH_EXECUTE, expected MH_DYLINKER"));
        let name = DYLINKER.replace("/usr/lib/dyld", "/usr/lib/other");
        assert!(judge(&name, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("LC_ID_DYLINKER name"));
        let none = DYLINKER.replace("LC_ID_DYLINKER", "LC_UUID");
        assert!(judge(&none, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("no LC_ID_DYLINKER"));
    }

    #[test]
    fn a_dynamic_linker_refuses_dependencies_undefined_symbols_and_wrong_entry() {
        let load = DYLINKER.replace(
            "Load command 5\n",
            "Load command 4\n      cmd LC_LOAD_DYLIB\n  cmdsize 56\n         name /usr/lib/libSystem.B.dylib\nLoad command 5\n",
        );
        assert!(judge(&load, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("LC_LOAD_DYLIB is present"));
        let undef_flag = DYLINKER.replace("NOUNDEFS DYLDLINK", "DYLDLINK");
        assert!(judge(&undef_flag, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("lack NOUNDEFS"));
        let undef_sym = DYLINKER.replace("nundefsym 0", "nundefsym 1");
        assert!(judge(&undef_sym, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("nundefsym is 1"));
        let entry = DYLINKER.replace("rip 0x0000000000001000", "rip 0x0000000000002000");
        assert!(judge(&entry, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("LC_UNIXTHREAD entry"));
        let no_symbol = DYLINKER.replace("__dyld_start\nMach", "_start\nMach");
        assert!(judge(&no_symbol, &DYLINKER_EXPECT)
            .unwrap_err()
            .contains("no __dyld_start symbol"));
        assert_eq!(filetype("dynamic-linker"), Some("DYLINKER"));
    }

    #[test]
    fn a_dylib_for_the_target_passes() {
        assert_eq!(judge(DYLIB, &X86_DYLIB), Ok(()));
    }

    #[test]
    fn the_wrong_cpu_or_file_type_is_refused() {
        let arm = Expect {
            cpu: "ARM64",
            ..X86_DYLIB
        };
        assert!(judge(DYLIB, &arm)
            .unwrap_err()
            .contains("cputype is X86_64"));
        let exe = Expect {
            filetype: "EXECUTE",
            ..X86_DYLIB
        };
        assert!(judge(DYLIB, &exe)
            .unwrap_err()
            .contains("MH_DYLIB, expected MH_EXECUTE"));
    }

    #[test]
    fn an_old_minos_or_another_platform_is_refused() {
        let old = DYLIB.replace("minos 26.5", "minos 11.0");
        assert!(judge(&old, &X86_DYLIB)
            .unwrap_err()
            .contains("minos is 11.0"));
        let ios = DYLIB.replace("platform macos", "platform ios");
        assert!(judge(&ios, &X86_DYLIB)
            .unwrap_err()
            .contains("platform is ios"));
        let none = DYLIB.replace("LC_BUILD_VERSION", "LC_VERSION_MIN_MACOSX");
        assert!(judge(&none, &X86_DYLIB)
            .unwrap_err()
            .contains("no LC_BUILD_VERSION"));
    }

    /// Kernel and kext outputs are held to magic and file type only (S02).
    #[test]
    fn a_kernel_output_needs_no_build_version() {
        let kernel = DYLIB
            .replace("DYLIB    10", "EXECUTE    10")
            .replace("LC_BUILD_VERSION", "LC_UUID");
        let expect = Expect {
            filetype: "EXECUTE",
            build_version: false,
            ..X86_DYLIB
        };
        assert_eq!(judge(&kernel, &expect), Ok(()));
    }

    #[test]
    fn objdump_text_for_a_non_macho_file_is_refused() {
        let text = "llvm-objdump: error: 'e.o': object is not a Mach-O file type.\n";
        assert!(judge(text, &X86_DYLIB)
            .unwrap_err()
            .contains("not a Mach-O file"));
    }

    #[test]
    fn an_elf_file_is_refused_before_objdump_runs() {
        let path = std::env::temp_dir().join(format!("forge-macho-elf-{}", std::process::id()));
        std::fs::write(&path, b"\x7fELF\x02\x01\x01\0").unwrap();
        let err = check(&path, &X86_DYLIB).unwrap_err();
        assert!(err.contains("E-FORMAT") && err.contains("is ELF"), "{err}");
        std::fs::remove_file(&path).ok();
    }

    /// S02 asks for MH_MAGIC_64; a universal file is refused in either byte
    /// order.
    #[test]
    fn a_universal_file_is_refused_by_its_magic() {
        let path = std::env::temp_dir().join(format!("forge-macho-fat-{}", std::process::id()));
        for magic in [
            [0xca, 0xfe, 0xba, 0xbe],
            [0xbe, 0xba, 0xfe, 0xca],
            [0xca, 0xfe, 0xba, 0xbf],
            [0xbf, 0xba, 0xfe, 0xca],
        ] {
            std::fs::write(&path, magic).unwrap();
            let err = check(&path, &X86_DYLIB).unwrap_err();
            assert!(
                err.contains("E-FORMAT") && err.contains("universal"),
                "{magic:x?}: {err}"
            );
        }
        std::fs::remove_file(&path).ok();
    }

    #[test]
    fn a_stub_has_only_the_names_of_its_own_architecture() {
        let tbd = "\
targets: [ x86_64-macos, arm64-macos ]
exports:
  - targets: [ x86_64-macos, arm64-macos ]
    symbols: [ _both ]
  - targets: [ x86_64-macos ]
    symbols: [ '_opendir$INODE64',
               _old ]
  - targets: [ arm64-macos ]
    symbols: [ _new ]
";
        assert_eq!(
            tbd_symbols(tbd, "x86_64"),
            ["_both", "_opendir$INODE64", "_old"]
        );
        assert_eq!(tbd_symbols(tbd, "arm64"), ["_both", "_new"]);
    }

    /// ld64.lld refuses an arm64 stub without an export trie.
    #[test]
    fn an_arm64_stub_exports_its_symbols_in_a_trie() {
        let tbd = "\
--- !tapi-tbd
tbd-version: 4
targets: [ x86_64-macos, arm64-macos ]
install-name: '/usr/lib/system/libstub.dylib'
current-version: 1
compatibility-version: 1
exports:
  - targets: [ x86_64-macos, arm64-macos ]
    symbols: [ _zeta, _alpha, _alpha_beta ]
";
        let bytes = stub_dylib(tbd, "arm64").unwrap();
        let u32_at = |i: usize| u32::from_le_bytes(bytes[i..i + 4].try_into().unwrap());
        let uleb = |b: &[u8], mut p: usize| {
            let (mut v, mut shift) = (0u64, 0u32);
            loop {
                let byte = b[p];
                p += 1;
                v |= ((byte & 0x7F) as u64) << shift;
                if byte & 0x80 == 0 {
                    return (v, p);
                }
                shift += 7;
            }
        };
        let mut cmd = 32usize;
        let mut export = None;
        for _ in 0..u32_at(16) {
            if u32_at(cmd) == LC_DYLD_INFO_ONLY {
                export = Some((u32_at(cmd + 40) as usize, u32_at(cmd + 44) as usize));
            }
            cmd += u32_at(cmd + 4) as usize;
        }
        let (off, size) = export.expect("LC_DYLD_INFO_ONLY");
        let trie = &bytes[off..off + size];
        for (name, addr) in [
            ("_zeta", 0x1000u64),
            ("_alpha", 0x1004),
            ("_alpha_beta", 0x1008),
        ] {
            let mut node = 0usize;
            for b in name.bytes() {
                let (term, p) = uleb(trie, node);
                let (count, mut q) = uleb(trie, p + term as usize);
                let mut next = None;
                for _ in 0..count {
                    let start = q;
                    while trie[q] != 0 {
                        q += 1;
                    }
                    let edge = &trie[start..q];
                    let (child, nq) = uleb(trie, q + 1);
                    q = nq;
                    if edge == [b] {
                        next = Some(child as usize);
                    }
                }
                node = next.unwrap_or_else(|| panic!("{name}: no edge '{}'", b as char));
            }
            let (term, p) = uleb(trie, node);
            assert!(term > 0, "{name}: no terminal");
            let (flags, p) = uleb(trie, p);
            let (found, _) = uleb(trie, p);
            assert_eq!(flags, 0, "{name}: export flags");
            assert_eq!(found, addr, "{name}: address");
        }
    }
}
