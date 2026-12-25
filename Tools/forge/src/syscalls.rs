// SPDX-License-Identifier: APSL-2.0
// Copyright (c) 2004-2014 Apple Inc. All rights reserved.
// Copyright (c) 2026 The GRAPHYX Authors
//
// @APPLE_OSREFERENCE_LICENSE_HEADER_START@
//
// This file contains Original Code and/or Modifications of Original Code
// as defined in and that are subject to the Apple Public Source License
// Version 2.0 (the 'License'). You may not use this file except in
// compliance with the License. Please obtain a copy of the License at
// http://www.opensource.apple.com/apsl/ and read it before using this
// file.
//
// The Original Code and all software distributed under the License are
// distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
// EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
// INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
// Please see the License for the specific language governing rights and
// limitations under the License.
//
// @APPLE_OSREFERENCE_LICENSE_HEADER_END@

//! `forge syscalls`: what xnu's `syscalls.master` becomes on the user side.
//!
//! Two of Apple's scripts read that file for user space, and neither can run
//! in this tree's build: `bsd/kern/makesyscalls.sh` is awk and
//! `libsyscall/xcodescripts/create-syscalls.pl` is Perl (ADR-17 keeps both
//! interpreters out). This file is a port of the part of each that user space
//! needs, so it carries their licence (ADR-39):
//!
//! - `forge syscalls header <syscalls.master> <out>` writes `sys/syscall.h`, the
//!   `SYS_<name>` numbers, byte for byte as `makesyscalls.sh <master> header`
//!   does.
//! - `forge syscalls stubs <syscalls.master> <libsyscall> <platform> <out>...`
//!   writes the system call stubs of `libsystem_kernel`. Apple's script
//!   writes one `.s` per call, a set a build graph cannot name ahead of the
//!   run, so the stubs it would generate are one file here, `stubs.S`, in the
//!   order of their symbol names. The hand-written stubs under `custom/` keep
//!   a file each, because their aliases must stand in the file that defines
//!   the symbol: `__<name>.S` is `custom/__<name>.s` with its aliases after
//!   it. `custom.S` and `SYS.h` are copies, so the generated files find
//!   `SYS.h` beside them and every one is preprocessed (`.S`).
//!
//! The stub text is the same for every architecture, as Apple's is: it is
//! written for `ARCHS = x86_64 arm64` and the preprocessor picks.

use std::collections::BTreeMap;
use std::path::Path;

const USAGE: &str = "usage: forge syscalls header <syscalls.master> <out>\n       \
                     forge syscalls stubs <syscalls.master> <libsyscall> <platform> <out>...\n       \
                     forge syscalls mig-attributes <template> <header> <out>";

pub fn run(args: &[String]) -> Result<(), String> {
    match args {
        [mode, master, out] if mode == "header" => {
            let text = read(Path::new(master))?;
            write(Path::new(out), header(&text, master)?.as_bytes())
        }
        [mode, master, libsyscall, platform, outs @ ..] if mode == "stubs" && !outs.is_empty() => {
            let text = read(Path::new(master))?;
            let files = stubs(&text, master, Path::new(libsyscall), platform)?;
            let mut wanted: BTreeMap<&str, &Path> = BTreeMap::new();
            for out in outs {
                let path = Path::new(out);
                let name = path.file_name().and_then(|n| n.to_str()).unwrap_or("");
                if wanted.insert(name, path).is_some() {
                    return Err(format!(
                        "error: forge syscalls: two outputs are named {name}"
                    ));
                }
            }
            // The outputs are the build's promise of what gets compiled, so a
            // stub this run writes and the build does not expect is an error,
            // not a file left beside the others.
            for name in files.keys() {
                if !wanted.contains_key(name.as_str()) {
                    return Err(format!(
                        "error: forge syscalls: {libsyscall} has the stub {name}, which no output names"
                    ));
                }
            }
            for (name, path) in wanted {
                let Some(bytes) = files.get(name) else {
                    return Err(format!(
                        "error: forge syscalls: no stub is named {name} (the stubs are {})",
                        files.keys().cloned().collect::<Vec<_>>().join(" ")
                    ));
                };
                write(path, bytes)?;
            }
            Ok(())
        }
        [mode, template, header, out] if mode == "mig-attributes" => {
            let template = read(Path::new(template))?;
            let header = read(Path::new(header))?;
            write(
                Path::new(out),
                mig_attributes(&template, &header).as_bytes(),
            )
        }
        _ => Err(USAGE.to_string()),
    }
}

/// `libsyscall/xcodescripts/filter_mig.awk`: the header mig wrote, with the
/// attributes `mach/add_attributes_to_mig.txt` names printed on a line before
/// each `kern_return_t <function>` they belong to. The template is blocks of
/// attribute lines between `%{` and `%}`, each followed by the functions that
/// get them; a function named under two blocks gets both.
fn mig_attributes(template: &str, header: &str) -> String {
    let mut prefix = String::new();
    let mut in_prefix = false;
    let mut attributes: BTreeMap<&str, String> = BTreeMap::new();
    for line in awk_lines(template) {
        if line.bytes().all(|b| b == b' ') || line.starts_with('#') {
            continue;
        }
        if line.contains("%{") {
            in_prefix = true;
            prefix.clear();
        } else if line.starts_with("%}") {
            in_prefix = false;
        } else if in_prefix {
            if !prefix.is_empty() {
                prefix.push('\n');
            }
            prefix.push_str(line);
        } else {
            match attributes.get_mut(line) {
                Some(have) if !have.is_empty() => {
                    have.push('\n');
                    have.push_str(&prefix);
                }
                _ => {
                    attributes.insert(line, prefix.clone());
                }
            }
        }
    }
    let mut out = String::with_capacity(header.len());
    for line in awk_lines(header) {
        if line.starts_with("kern_return_t") {
            let function = line.split([' ', '\t']).filter(|w| !w.is_empty()).nth(1);
            if let Some(found) = function.and_then(|f| attributes.get(f)) {
                out.push_str(found);
                out.push('\n');
            }
        }
        out.push_str(line);
        out.push('\n');
    }
    out
}

/// The records awk reads: one per newline, and a last line without one counts.
fn awk_lines(text: &str) -> impl Iterator<Item = &str> {
    let body = text.strip_suffix('\n').unwrap_or(text);
    body.split('\n')
        .take(if text.is_empty() { 0 } else { usize::MAX })
}

fn read(path: &Path) -> Result<String, String> {
    std::fs::read_to_string(path)
        .map_err(|e| format!("error: forge syscalls: cannot read {}: {e}", path.display()))
}

fn write(path: &Path, bytes: &[u8]) -> Result<(), String> {
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir).map_err(|e| {
            format!(
                "error: forge syscalls: cannot create {}: {e}",
                dir.display()
            )
        })?;
    }
    std::fs::write(path, bytes).map_err(|e| {
        format!(
            "error: forge syscalls: cannot write {}: {e}",
            path.display()
        )
    })
}

/// The comment `makesyscalls.sh` puts at the top of every file it writes. The
/// last line names the file it read with the build directory taken off, which
/// in xnu's build is always this.
const LEGAL: &str = "/*
 * Copyright (c) 2004-2008 Apple Inc. All rights reserved.
 *\x20
 * @APPLE_OSREFERENCE_LICENSE_HEADER_START@
 *\x20
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. The rights granted to you under the License
 * may not be used to create, or enable the creation or redistribution of,
 * unlawful or unlicensed copies of an Apple operating system, or to
 * circumvent, violate, or enable the circumvention or violation of, any
 * terms of an Apple operating system software license agreement.
 *\x20
 * Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this file.
 *\x20
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 *\x20
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 *\x20
 *\x20
 * System call switch table.
 *
 * DO NOT EDIT-- this file is automatically generated.
 * created from /bsd.syscalls.master
 */

";

/// `sys/syscall.h`, as `makesyscalls.sh <master> header` writes it.
///
/// The script numbers the rows itself and refuses a row whose number is not
/// the next one. `#if` remembers the number and `#else` goes back to it, so
/// both arms of a conditional number the same calls; a call the `#else` arm
/// retires (`nosys`) leaves no comment, since the `#if` arm already named it.
pub fn header(master: &str, file: &str) -> Result<String, String> {
    let mut out = String::from(LEGAL);
    out.push_str("#ifndef _SYS_SYSCALL_H_\n#define\t_SYS_SYSCALL_H_\n\n");
    out.push_str("#include <sys/appleapiopts.h>\n#ifdef __APPLE_API_PRIVATE\n");
    let mut number: u32 = 0;
    let mut saved: u32 = 0;
    let mut in_else = false;
    for (index, raw) in master.lines().enumerate() {
        let at = |what: &str| format!("error: forge syscalls: {file}:{}: {what}", index + 1);
        // The script's first line of awk skips line 1, whatever it holds.
        if index == 0 {
            continue;
        }
        let line = raw.replace('$', "");
        if line.ends_with('\\') {
            return Err(at("a line continued with a backslash is not read"));
        }
        if line.starts_with('#') {
            let word = line.split_whitespace().next().unwrap_or("");
            if word.starts_with("#include") {
            } else if word.starts_with("#if") {
                saved = number;
                in_else = false;
            } else if word.starts_with("#else") {
                number = saved;
                in_else = true;
            } else {
                in_else = false;
            }
            continue;
        }
        let spaced = punctuation_spaced(&line);
        let f: Vec<&str> = spaced.split_whitespace().collect();
        if f.is_empty() || f[0].starts_with(';') {
            continue;
        }
        if f[0].parse::<u32>().ok() != Some(number) {
            return Err(at(&format!("syscall number out of sync at {number}")));
        }
        if f.get(3) != Some(&"{") {
            return Err(at("expected { after the files column"));
        }
        let Some(close) = (4..f.len()).find(|&i| f[i] == "}") else {
            return Err(at("invalid call name and arguments"));
        };
        let mut comment = String::from(" ");
        if close + 1 < f.len() - 1 && f[close + 1] == "{" {
            let Some(end) = (close + 1..f.len()).find(|&i| f[i] == "}") else {
                return Err(at("invalid comments"));
            };
            for word in &f[close + 2..end] {
                comment.push_str(word);
                comment.push(' ');
            }
        }
        let mut end = close - 1;
        if f[end] != ";" {
            return Err(at("expected ; before }"));
        }
        end -= 1;
        if f[end] == "NO_SYSCALL_STUB" {
            end -= 1;
        }
        if f[end] != ")" || f.get(6) != Some(&"(") {
            return Err(at("expected a prototype: type name(arguments)"));
        }
        let files = f[2];
        if files != "ALL" && !files.contains(['T', 'N', 'H', 'P']) {
            return Err(at(&format!("invalid files keyword {files}")));
        }
        if files == "ALL" || files.contains('H') {
            let name = f[5].strip_prefix("sys_").unwrap_or(f[5]);
            let name = if number == 0 { "syscall" } else { name };
            if name != "nosys" && name != "enosys" {
                // The number is put at column 30, after at least one space.
                let width = "SYS_".len() + name.len() + 12;
                let pad = 1 + 30usize.saturating_sub(width);
                out.push_str(&format!("#define\tSYS_{name}{}{number}\n", " ".repeat(pad)));
            } else if !in_else {
                out.push_str(&format!("\t\t\t/* {number} {comment}*/\n"));
            }
        }
        number += 1;
    }
    out.push_str(&format!("#define\tSYS_MAXSYSCALL\t{number}\n"));
    out.push_str("#define\tSYS_invalid\t63\n");
    out.push_str("\n#endif /* __APPLE_API_PRIVATE */\n#endif /* !_SYS_SYSCALL_H_ */\n");
    Ok(out)
}

/// The script's sed: a space each side of `{ } ( ) * , ;`, so each is a field.
fn punctuation_spaced(line: &str) -> String {
    let mut out = String::with_capacity(line.len() + 16);
    for c in line.chars() {
        if "{}()*,;".contains(c) {
            out.push(' ');
            out.push(c);
            out.push(' ');
        } else {
            out.push(c);
        }
    }
    out
}

/// The architectures the stubs are written for, as `ARCHS` names them to
/// Apple's script.
const ARCHS: [&str; 2] = ["x86_64", "arm64"];

/// The size in bytes of each argument type the script knows. Only i386 reads
/// the sum, but a type missing here still stops the run, which is how a new
/// type in `syscalls.master` is noticed.
const TYPE_BYTES: [(&str, u32); 36] = [
    ("au_asid_t", 4),
    ("sae_associd_t", 4),
    ("caddr_t", 4),
    ("caddr_ut", 4),
    ("sae_connid_t", 4),
    ("gid_t", 4),
    ("id_t", 4),
    ("idtype_t", 4),
    ("int", 4),
    ("int32_t", 4),
    ("int64_t", 8),
    ("key_t", 4),
    ("long", 4),
    ("mach_port_name_t", 4),
    ("mode_t", 4),
    ("off_t", 8),
    ("pid_t", 4),
    ("semun_t", 4),
    ("sigset_t", 4),
    ("size_t", 4),
    ("size_ut", 4),
    ("socklen_t", 4),
    ("ssize_t", 4),
    ("u_int", 4),
    ("u_long", 4),
    ("uid_t", 4),
    ("uint32_t", 4),
    ("uint64_t", 8),
    ("user_addr_t", 4),
    ("user_addr_ut", 4),
    ("user_long_t", 4),
    ("user_size_t", 4),
    ("user_size_ut", 4),
    ("user_ssize_t", 4),
    ("user_ulong_t", 4),
    ("uuid_t", 4),
];

/// Types whose size differs between user space and the kernel, and how the
/// value is widened on the way in.
const MISMATCH: [(&str, &str); 7] = [
    ("long", "SIGN_EXTEND"),
    ("size_t", "ZERO_EXTEND"),
    ("size_ut", "ZERO_EXTEND"),
    ("u_long", "ZERO_EXTEND"),
    ("user_size_t", "ZERO_EXTEND"),
    ("user_size_ut", "ZERO_EXTEND"),
    ("user_ssize_t", "SIGN_EXTEND"),
];

/// The calls that are cancellation points: their stubs report an error
/// through `cerror`, every other through `cerror_nocancel`.
const CANCELABLE: [&str; 59] = [
    "accept",
    "access",
    "aio_suspend",
    "close",
    "connect",
    "connectx",
    "disconnectx",
    "faccessat",
    "fcntl",
    "fdatasync",
    "fpathconf",
    "fstat",
    "fstatat",
    "fsync",
    "getlogin",
    "ioctl",
    "link",
    "linkat",
    "lseek",
    "lstat",
    "msgrcv",
    "msgsnd",
    "msync",
    "open",
    "openat",
    "pathconf",
    "peeloff",
    "poll",
    "posix_spawn",
    "pread",
    "preadv",
    "pselect",
    "pwrite",
    "pwritev",
    "read",
    "readv",
    "recvfrom",
    "recvmsg",
    "rename",
    "renameat",
    "rename_ext",
    "__semwait_signal",
    "__sigwait",
    "select",
    "sem_wait",
    "semop",
    "sendmsg",
    "sendto",
    "sigsuspend",
    "stat",
    "symlink",
    "symlinkat",
    "sync",
    "unlink",
    "unlinkat",
    "wait4",
    "waitid",
    "write",
    "writev",
];

#[derive(Default)]
struct Symbol {
    /// The call's name: `SYS_<syscall>` is its number.
    syscall: String,
    asm_sym: String,
    /// No stub under the plain name: `NO_SYSCALL_STUB`, or a custom stub.
    private: bool,
    /// The file under `custom/` that holds a hand-written stub.
    custom: Option<String>,
    nargs: usize,
    bytes: u32,
    /// Architecture to the other names this stub answers to there.
    aliases: BTreeMap<String, Vec<String>>,
    /// (argument index, how it is widened), for arm64.
    mismatch: Vec<(usize, &'static str)>,
    /// Architectures where an alias takes this symbol's own name.
    except: Vec<String>,
    /// The call may be missing from the headers (`#ifndef RC_HIDE...`).
    allow_missing: bool,
}

/// The line is `#`, spaces, `word`, spaces, one token and nothing more: that
/// token. It is how the script reads `#if NAME` and `#ifndef NAME`, so a line
/// with a comment after the name is not one.
fn directive<'a>(line: &'a str, word: &str) -> Option<&'a str> {
    let rest = line.strip_prefix('#')?.trim_start().strip_prefix(word)?;
    let token = rest.trim_start();
    (token.len() < rest.len() && !token.is_empty() && !token.contains(char::is_whitespace))
        .then_some(token)
}

fn starts_directive(line: &str, word: &str) -> bool {
    line.strip_prefix('#')
        .is_some_and(|rest| rest.trim_start().starts_with(word))
}

/// The calls of `syscalls.master`, by name. Every macro of an `#if` line is
/// taken as defined, except `COMPAT_GETFSSTAT`.
fn read_master(master: &str, file: &str) -> Result<BTreeMap<String, Symbol>, String> {
    let mut symbols = BTreeMap::new();
    symbols.insert(
        "syscall".to_string(),
        Symbol {
            syscall: "syscall".into(),
            asm_sym: "_syscall".into(),
            ..Symbol::default()
        },
    );
    let mut skip = 0i32;
    let mut allow_missing = false;
    for (index, line) in master.lines().enumerate() {
        let at = |what: String| format!("error: forge syscalls: {file}:{}: {what}", index + 1);
        if starts_directive(line, "endif") {
            skip = 0;
            allow_missing = false;
            continue;
        }
        if starts_directive(line, "else") {
            skip = -skip;
            allow_missing = false;
            continue;
        }
        if directive(line, "ifndef").is_some_and(|name| name.starts_with("RC_HIDE")) {
            skip = 1;
            allow_missing = true;
        }
        if let Some(name) = directive(line, "if") {
            skip = if name == "COMPAT_GETFSSTAT" { -1 } else { 1 };
            continue;
        }
        if skip < 0 || !line.starts_with(|c: char| c.is_ascii_digit()) {
            continue;
        }
        let proto = line
            .find('{')
            .map(|open| line[open + 1..].trim_start())
            .unwrap_or("");
        let proto = proto
            .find('}')
            .map_or(proto, |close| &proto[..close])
            .trim_end();
        if proto.is_empty() || !proto.ends_with(';') {
            return Err(at("no function prototype".into()));
        }
        let (Some(open), Some(close)) = (proto.find('('), proto.find(')')) else {
            return Err(at("no function prototype".into()));
        };
        let no_stub = proto[close + 1..]
            .trim_start()
            .strip_prefix("NO_SYSCALL_STUB")
            .is_some_and(|rest| rest.trim_start() == ";");
        let name = proto[..open].split_whitespace().last().unwrap_or("");
        if name.contains("nosys") {
            continue;
        }
        let name = name.strip_prefix("sys_").unwrap_or(name);
        let args = proto[open + 1..close].trim();
        let mut symbol = Symbol {
            syscall: name.to_string(),
            asm_sym: if no_stub {
                format!("___{name}")
            } else {
                format!("_{name}")
            },
            private: no_stub,
            allow_missing,
            ..Symbol::default()
        };
        if !args.is_empty() && args != "void" {
            for (i, arg) in args.split(',').enumerate() {
                // Take the argument's name off, then any qualifier.
                let ty = arg
                    .trim_end_matches(|c: char| c.is_alphanumeric() || c == '_')
                    .trim_end();
                symbol.nargs += 1;
                if ty.ends_with('*') {
                    symbol.bytes += 4;
                    continue;
                }
                let ty = ty.split_whitespace().last().unwrap_or("");
                let Some((_, bytes)) = TYPE_BYTES.iter().find(|(t, _)| *t == ty) else {
                    return Err(at(format!("{name}: unknown type '{ty}'")));
                };
                symbol.bytes += bytes;
                if let Some((_, extend)) = MISMATCH.iter().find(|(t, _)| *t == ty) {
                    symbol.mismatch.push((i, extend));
                }
            }
        }
        symbols.insert(name.to_string(), symbol);
    }
    Ok(symbols)
}

/// A call with a file under `custom/` keeps that stub. If the master file
/// asked for a plain stub too, the plain name becomes an alias of the custom
/// one, which is always the double-underbar symbol.
fn find_custom(symbols: &mut BTreeMap<String, Symbol>, custom: &Path) {
    for (name, symbol) in symbols.iter_mut() {
        let source = format!("__{name}.s");
        if !custom.join(&source).is_file() {
            continue;
        }
        symbol.custom = Some(source);
        if !symbol.private {
            for arch in ARCHS {
                symbol
                    .aliases
                    .entry(arch.to_string())
                    .or_default()
                    .push(symbol.asm_sym.clone());
            }
            symbol.asm_sym = format!("__{}", symbol.asm_sym);
            symbol.private = true;
        }
    }
}

/// Reads `<platform>/<arch>/syscall.map`, then the map every platform shares:
/// each line is an alias and the stub it names.
fn read_aliases(
    symbols: &mut BTreeMap<String, Symbol>,
    platforms: &Path,
    platform: &str,
) -> Result<(), String> {
    let by_asm: BTreeMap<String, String> = symbols
        .iter()
        .map(|(name, s)| (s.asm_sym.clone(), name.clone()))
        .collect();
    for arch in ARCHS {
        let maps = [
            platforms.join(platform).join(arch).join("syscall.map"),
            platforms.join("syscall.map"),
        ];
        for map in maps {
            for line in read(&map)?.lines() {
                if line.starts_with('#') {
                    continue;
                }
                let mut words = line.split_whitespace();
                let (Some(alias), Some(target)) = (words.next(), words.next()) else {
                    continue;
                };
                let mut taken = false;
                for symbol in symbols.values_mut() {
                    let named = symbol.asm_sym == target
                        || (!symbol.private
                            && symbol.asm_sym == target.strip_prefix("__").unwrap_or(target));
                    if !named {
                        continue;
                    }
                    let aliases = symbol.aliases.entry(arch.to_string()).or_default();
                    if aliases.iter().any(|a| a == alias) {
                        return Err(format!(
                            "error: forge syscalls: {}: {arch} {} -> {alias}: duplicate alias",
                            map.display(),
                            symbol.asm_sym
                        ));
                    }
                    aliases.push(alias.to_string());
                    taken = true;
                }
                // An alias that takes a stub's own name moves that stub to
                // the double-underbar name on this architecture.
                if taken {
                    if let Some(over) = by_asm.get(alias).and_then(|n| symbols.get_mut(n)) {
                        if !over.except.iter().any(|a| a == arch) {
                            over.except.push(arch.to_string());
                        }
                    }
                }
            }
        }
    }
    Ok(())
}

/// The two lines Apple's script starts each generated stub file with.
#[cfg(test)]
fn stub_prologue(symbol: &Symbol) -> String {
    format!(
        "#define __SYSCALL_32BIT_ARG_BYTES {}\n#include \"SYS.h\"\n\n",
        symbol.bytes
    )
}

fn stub_body(symbol: &Symbol) -> String {
    let name = &symbol.syscall;
    let asm = &symbol.asm_sym;
    let excepted = |arch: &str| symbol.except.iter().any(|a| a == arch);
    let conditions: Vec<String> = ARCHS
        .iter()
        .filter(|a| !excepted(a))
        .map(|a| format!("defined(__{a}__)"))
        .collect();
    let has_arm64 = !excepted("arm64");
    let cerror = if CANCELABLE.contains(&name.as_str()) {
        "cerror"
    } else {
        "cerror_nocancel"
    };
    let mut out = String::new();
    if symbol.allow_missing {
        out.push_str(&format!("#ifdef SYS_{name}\n"));
    }
    if !conditions.is_empty() {
        out.push_str(&format!(
            "#ifndef SYS_{name}\n#error \"SYS_{name} not defined. The header files libsyscall \
             is building against do not match syscalls.master.\"\n#endif\n\n"
        ));
    }
    if has_arm64 {
        out.push_str(&format!("#if defined(__arm64__)\nMI_ENTRY_POINT({asm})\n"));
        for (index, extend) in &symbol.mismatch {
            out.push_str(&format!("{extend}({index})\n"));
        }
        out.push_str(&format!(
            "SYSCALL_NONAME({name}, {}, {cerror})\nret\n#else\n",
            symbol.nargs
        ));
    }
    if !conditions.is_empty() {
        out.push_str(&format!(
            "#if {}\n__SYSCALL2({asm}, {name}, {}, {cerror})\n",
            conditions.join(" || "),
            symbol.nargs
        ));
        if !symbol.private && conditions.len() < ARCHS.len() {
            out.push_str(&format!(
                "#else\n__SYSCALL2(__{asm}, {name}, {}, {cerror})\n",
                symbol.nargs
            ));
        }
        out.push_str("#endif\n\n");
    }
    if symbol.allow_missing {
        out.push_str("#endif\n");
    }
    if has_arm64 {
        out.push_str("#endif\n\n");
    }
    out
}

fn alias_text(symbol: &Symbol) -> String {
    let mut out = String::new();
    if symbol.allow_missing {
        out.push_str(&format!("#ifdef SYS_{}\n", symbol.syscall));
    }
    for arch in ARCHS {
        let Some(aliases) = symbol.aliases.get(arch).filter(|a| !a.is_empty()) else {
            continue;
        };
        out.push_str(&format!("#if defined(__{arch}__)\n"));
        let target = if symbol.except.iter().any(|a| a == arch) {
            format!("__{}", symbol.asm_sym)
        } else {
            symbol.asm_sym.clone()
        };
        for alias in aliases {
            out.push_str(&format!("\t.globl\t{alias}\n\t.set\t{alias}, {target}\n"));
        }
        out.push_str("#endif\n\n");
    }
    if symbol.allow_missing {
        out.push_str("#endif\n");
    }
    out
}

fn symbols_of(
    master: &str,
    file: &str,
    libsyscall: &Path,
    platform: &str,
) -> Result<BTreeMap<String, Symbol>, String> {
    let mut symbols = read_master(master, file)?;
    find_custom(&mut symbols, &libsyscall.join("custom"));
    read_aliases(&mut symbols, &libsyscall.join("Platforms"), platform)?;
    Ok(symbols)
}

/// Every file the stubs are made of, by name.
pub fn stubs(
    master: &str,
    file: &str,
    libsyscall: &Path,
    platform: &str,
) -> Result<BTreeMap<String, Vec<u8>>, String> {
    let symbols = symbols_of(master, file, libsyscall, platform)?;
    let custom = libsyscall.join("custom");
    let copy = |name: &str| {
        std::fs::read(custom.join(name)).map_err(|e| {
            format!(
                "error: forge syscalls: cannot read {}: {e}",
                custom.join(name).display()
            )
        })
    };
    let mut files: BTreeMap<String, Vec<u8>> = BTreeMap::new();
    files.insert("SYS.h".into(), copy("SYS.h")?);
    files.insert("custom.S".into(), copy("custom.s")?);
    let mut by_asm: Vec<&Symbol> = symbols.values().collect();
    by_asm.sort_by(|a, b| a.asm_sym.cmp(&b.asm_sym));
    // One prologue serves every stub: only i386 reads the argument bytes, and
    // SYS.h has no include guard to make a second include free.
    let mut all = String::from("#define __SYSCALL_32BIT_ARG_BYTES 0\n#include \"SYS.h\"\n\n");
    for symbol in by_asm {
        match &symbol.custom {
            Some(source) => {
                let mut bytes = copy(source)?;
                bytes.extend_from_slice(alias_text(symbol).as_bytes());
                files.insert(source.replace(".s", ".S"), bytes);
            }
            None => {
                all.push_str(&stub_body(symbol));
                all.push_str(&alias_text(symbol));
            }
        }
    }
    files.insert("stubs.S".into(), all.into_bytes());
    Ok(files)
}

/// What Apple's script writes for each call, by the file name it uses
/// (`<symbol>.s`): the reference a run of that script is compared with.
#[cfg(test)]
fn apple_files(
    master: &str,
    libsyscall: &Path,
    platform: &str,
) -> Result<BTreeMap<String, String>, String> {
    let symbols = symbols_of(master, "syscalls.master", libsyscall, platform)?;
    let mut files = BTreeMap::new();
    for symbol in symbols.values() {
        let text = match &symbol.custom {
            Some(source) => {
                let path = libsyscall.join("custom").join(source);
                read(&path)? + &alias_text(symbol)
            }
            None => stub_prologue(symbol) + &stub_body(symbol) + &alias_text(symbol),
        };
        files.insert(format!("{}.s", symbol.asm_sym), text);
    }
    Ok(files)
}

#[cfg(test)]
mod tests {
    use super::*;

    const MASTER: &str = "\
;/*
; comment
;*/
#include <sys/param.h>

0\tAUE_NULL\tALL\t{ int nosys(void); }   { indirect syscall }
1\tAUE_EXIT\tALL\t{ void exit(int rval) NO_SYSCALL_STUB; }
2\tAUE_NULL\tALL\t{ user_ssize_t read(int fd, user_addr_t cbuf, user_size_t nbyte); }
3\tAUE_NULL\tALL\t{ int enosys(void); }   { old creat }
#if SOCKETS
4\tAUE_NULL\tALL\t{ int sys_accept(int s, caddr_t name, socklen_t\t*anamelen) NO_SYSCALL_STUB; }
#else
4\tAUE_NULL\tALL\t{ int nosys(void); }
#endif /* SOCKETS */
5\tAUE_NULL\tT\t{ int hidden(void); }
6\tAUE_NULL\tALL\t{ int a_rather_long_system_call_name(long value); }
";

    #[test]
    fn the_header_numbers_each_call_and_comments_a_retired_one() {
        let h = header(MASTER, "m").expect("header");
        let body = h
            .split("#ifdef __APPLE_API_PRIVATE\n")
            .nth(1)
            .expect("body");
        assert_eq!(
            body,
            "#define\tSYS_syscall        0\n\
             #define\tSYS_exit           1\n\
             #define\tSYS_read           2\n\
             \t\t\t/* 3  old creat */\n\
             #define\tSYS_accept         4\n\
             #define\tSYS_a_rather_long_system_call_name 6\n\
             #define\tSYS_MAXSYSCALL\t7\n\
             #define\tSYS_invalid\t63\n\
             \n#endif /* __APPLE_API_PRIVATE */\n#endif /* !_SYS_SYSCALL_H_ */\n"
        );
        assert!(h.starts_with("/*\n * Copyright (c) 2004-2008 Apple Inc."));
    }

    #[test]
    fn a_number_out_of_order_is_refused_with_its_line() {
        let bad = MASTER.replace("\n2\tAUE", "\n7\tAUE");
        let err = header(&bad, "m").expect_err("out of sync");
        assert!(
            err.contains("m:8: syscall number out of sync at 2"),
            "{err}"
        );
    }

    fn tree(tag: &str) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!("forge-syscalls-{tag}-{}", std::process::id()));
        for sub in [
            "custom",
            "Platforms/MacOSX/x86_64",
            "Platforms/MacOSX/arm64",
        ] {
            std::fs::create_dir_all(dir.join(sub)).expect("mkdir");
        }
        let put = |path: &str, text: &str| std::fs::write(dir.join(path), text).expect("write");
        put("custom/SYS.h", "/* SYS.h */\n");
        put("custom/custom.s", "/* custom */\n");
        put("custom/__read.s", "/* read by hand */\n");
        put("Platforms/syscall.map", "# shared\n_quit\t___exit\n");
        put(
            "Platforms/MacOSX/x86_64/syscall.map",
            "_accept$NOCANCEL\t___accept\n_a_rather_long_system_call_name\t___exit\n",
        );
        put("Platforms/MacOSX/arm64/syscall.map", "");
        dir
    }

    #[test]
    fn a_generated_stub_is_written_for_both_architectures_with_its_aliases() {
        let dir = tree("stub");
        let files = stubs(MASTER, "m", &dir, "MacOSX").expect("stubs");
        let names: Vec<&str> = files.keys().map(String::as_str).collect();
        assert_eq!(names, ["SYS.h", "__read.S", "custom.S", "stubs.S"]);
        let all = String::from_utf8(files["stubs.S"].clone()).expect("utf8");
        assert!(all.starts_with("#define __SYSCALL_32BIT_ARG_BYTES 0\n#include \"SYS.h\"\n\n"));
        // accept is a cancellation point, private, and aliased on x86_64 only.
        assert!(
            all.contains(
                "#if defined(__arm64__)\nMI_ENTRY_POINT(___accept)\n\
                 SYSCALL_NONAME(accept, 3, cerror)\nret\n#else\n\
                 #if defined(__x86_64__) || defined(__arm64__)\n\
                 __SYSCALL2(___accept, accept, 3, cerror)\n#endif\n\n#endif\n\n\
                 #if defined(__x86_64__)\n\t.globl\t_accept$NOCANCEL\n\
                 \t.set\t_accept$NOCANCEL, ___accept\n#endif\n\n"
            ),
            "{all}"
        );
        // An alias took this call's own name on x86_64: there the stub is the
        // double-underbar symbol, and arm64 keeps the plain one and widens
        // the long argument.
        assert!(
            all.contains(
                "#if defined(__arm64__)\nMI_ENTRY_POINT(_a_rather_long_system_call_name)\n\
                 SIGN_EXTEND(0)\n\
                 SYSCALL_NONAME(a_rather_long_system_call_name, 1, cerror_nocancel)\nret\n#else\n\
                 #if defined(__arm64__)\n\
                 __SYSCALL2(_a_rather_long_system_call_name, a_rather_long_system_call_name, 1, cerror_nocancel)\n\
                 #else\n\
                 __SYSCALL2(___a_rather_long_system_call_name, a_rather_long_system_call_name, 1, cerror_nocancel)\n\
                 #endif\n\n#endif\n\n"
            ),
            "{all}"
        );
        assert!(all.contains("\t.set\t_quit, ___exit\n"), "{all}");
        assert!(!all.contains("nosys") && !all.contains("_read,"), "{all}");
    }

    #[test]
    fn a_custom_stub_keeps_its_file_and_gains_the_plain_name_as_an_alias() {
        let dir = tree("custom");
        let files = stubs(MASTER, "m", &dir, "MacOSX").expect("stubs");
        assert_eq!(
            String::from_utf8(files["__read.S"].clone()).expect("utf8"),
            "/* read by hand */\n\
             #if defined(__x86_64__)\n\t.globl\t_read\n\t.set\t_read, ___read\n#endif\n\n\
             #if defined(__arm64__)\n\t.globl\t_read\n\t.set\t_read, ___read\n#endif\n\n"
        );
        let apple = apple_files(MASTER, &dir, "MacOSX").expect("apple");
        assert!(apple["___exit.s"].starts_with("#define __SYSCALL_32BIT_ARG_BYTES 4\n"));
        assert!(apple.contains_key("___read.s") && apple.contains_key("_syscall.s"));
    }

    #[test]
    fn an_unknown_argument_type_names_the_call() {
        let bad = MASTER.replace("long value", "wide_t value");
        let err = stubs(&bad, "m", &tree("type"), "MacOSX").expect_err("unknown type");
        assert!(
            err.contains("m:16: a_rather_long_system_call_name: unknown type 'wide_t'"),
            "{err}"
        );
    }

    #[test]
    fn the_outputs_named_must_be_the_stubs_written() {
        let dir = tree("outs");
        let master = dir.join("syscalls.master");
        std::fs::write(&master, MASTER).expect("write");
        let out = dir.join("out");
        let arg = |s: &str| s.to_string();
        let path = |name: &str| out.join(name).display().to_string();
        let base = vec![
            arg("stubs"),
            master.display().to_string(),
            dir.display().to_string(),
            arg("MacOSX"),
            path("SYS.h"),
            path("custom.S"),
            path("stubs.S"),
        ];
        let err = run(&base).expect_err("__read.S is not named");
        assert!(
            err.contains("has the stub __read.S, which no output names"),
            "{err}"
        );
        let mut extra = base.clone();
        extra.extend([path("__read.S"), path("__write.S")]);
        let err = run(&extra).expect_err("__write.S is not written");
        assert!(err.contains("no stub is named __write.S"), "{err}");
        let mut exact = base;
        exact.push(path("__read.S"));
        run(&exact).expect("the exact set");
        assert!(out.join("stubs.S").is_file() && out.join("__read.S").is_file());
    }

    /// filter_mig.awk on a template with two blocks: comment and blank lines
    /// are skipped, a function under two blocks gets both prefixes, and only
    /// the second word of a `kern_return_t` line is looked up.
    #[test]
    fn mig_attributes_go_before_the_functions_the_template_names() {
        let template = "# comment\n\n%{\n__A\n__B\n%}\nfirst\nboth\n\n%{\n__C\n%}\nboth\n";
        let header = "kern_return_t first\n(\n);\nkern_return_t\tboth\n(\n);\n\
                      kern_return_t other\nkern_return_t\nextern int first;";
        assert_eq!(
            mig_attributes(template, header),
            "__A\n__B\nkern_return_t first\n(\n);\n__A\n__B\n__C\nkern_return_t\tboth\n(\n);\n\
             kern_return_t other\nkern_return_t\nextern int first;\n"
        );
        assert_eq!(mig_attributes(template, ""), "");
        assert_eq!(mig_attributes("", "int x;\n"), "int x;\n");
    }
}
