// SPDX-License-Identifier: APSL-2.0
// Copyright (c) 2007-2025 Apple Inc. All rights reserved.
// Copyright (c) 2026 The GRAPHYX Authors
//
// @APPLE_LICENSE_HEADER_START@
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
// @APPLE_LICENSE_HEADER_END@

//! `libc-features.h`, the groups of `#ifdef`s Libc compiles with, written
//! from `Platforms/<platform>/Makefile.<arch>.inc` (or `Makefile.inc`).
//! Apple's generator is `Libraries/Libc/xcodescripts/generate_features.pl`;
//! this tree's build keeps Perl out (ADR-17), so this file is a port of the
//! script's three modes and carries Libc's licence (ADR-39, ADR-106):
//!
//! - `forge libc-features [--arch <arch>] <source-root> <platform> <out>` writes
//!   the header for one architecture. Without `--arch` the target is the
//!   `-graphyx` suffix of the current directory's name, as ninja runs it
//!   from `build/<target>/`.
//! - `--bash` prints `FEATURE=<n>` pairs and `--unifdef` prints the `-D`/`-U`
//!   flags the script derives, in sorted order rather than Perl's hash order.

use std::collections::BTreeMap;
use std::path::Path;

const USAGE: &str =
    "usage: forge libc-features [--arch <arch>] [--bash|--unifdef] <source-root> <platform> <out>";

#[derive(Clone, Copy, PartialEq)]
enum Mode {
    Header,
    Bash,
    Unifdef,
}

pub fn run(args: &[String]) -> Result<(), String> {
    let mut arch: Option<String> = None;
    let mut mode = Mode::Header;
    let mut positional: Vec<&str> = Vec::new();
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--arch" => {
                i += 1;
                arch = Some(args.get(i).ok_or_else(|| USAGE.to_string())?.clone());
            }
            "--bash" => mode = Mode::Bash,
            "--unifdef" => mode = Mode::Unifdef,
            arg if arg.starts_with("--") => return Err(USAGE.to_string()),
            other => positional.push(other),
        }
        i += 1;
    }
    let [root, platform, out] = positional.as_slice() else {
        return Err(USAGE.to_string());
    };
    let arch = match arch {
        Some(arch) => arch,
        None => target_arch()?,
    };
    let moves_localtime = !(platform.contains("simulator") || platform.contains("macos"));
    let tz_symlink = !platform.contains("simulator");
    let platform_dir = platform.replacen("simulator", "os", 1);
    let (features, nested) = parse(Path::new(root), &platform_dir, &arch)?;
    match mode {
        Mode::Header => {
            if nested != 0 {
                return Err(
                    "error: forge libc-features: Unbalanced .if/.endif directive".to_string(),
                );
            }
            write_if_changed(Path::new(out), &header(&arch, &features))
        }
        Mode::Bash => {
            let mut line = String::new();
            for (name, value) in &features {
                line.push_str(&format!("{name}={value} "));
            }
            println!("{line}");
            Ok(())
        }
        Mode::Unifdef => {
            let mut flags: BTreeMap<&str, bool> = BTreeMap::new();
            flags.insert("UNIFDEF_BLOCKS", true);
            flags.insert(
                "UNIFDEF_DRIVERKIT",
                std::env::var_os("DRIVERKITSDK").is_some(),
            );
            flags.insert(
                "UNIFDEF_LEGACY_64_APIS",
                features.contains_key("FEATURE_LEGACY_64_APIS"),
            );
            flags.insert(
                "UNIFDEF_LEGACY_RUNE_APIS",
                features.contains_key("FEATURE_LEGACY_RUNE_APIS"),
            );
            flags.insert(
                "UNIFDEF_LEGACY_UTMP_APIS",
                features.contains_key("FEATURE_LEGACY_UTMP_APIS"),
            );
            flags.insert(
                "UNIFDEF_POSIX_ILP32_ALLOW",
                features.contains_key("FEATURE_POSIX_ILP32_ALLOW"),
            );
            flags.insert(
                "UNIFDEF_MOVE_LOCALTIME",
                features.contains_key("FEATURE_MOVE_LOCALTIME") || moves_localtime,
            );
            flags.insert(
                "UNIFDEF_TZDIR_SYMLINK",
                features.contains_key("FEATURE_TZDIR_SYMLINK") || tz_symlink,
            );
            let mut line = String::new();
            for (name, on) in flags {
                line.push(' ');
                line.push_str(if on { "-D" } else { "-U" });
                line.push_str(name);
            }
            println!("{line}");
            Ok(())
        }
    }
}

fn target_arch() -> Result<String, String> {
    let cwd = std::env::current_dir()
        .map_err(|e| format!("error: forge libc-features: cannot read current directory: {e}"))?;
    let name = cwd.file_name().and_then(|n| n.to_str()).ok_or_else(|| {
        format!(
            "error: forge libc-features: cannot tell the target from {}",
            cwd.display()
        )
    })?;
    arch_from_target(name).ok_or_else(|| {
        format!("error: forge libc-features: cannot tell the target from {name}; pass --arch")
    })
}

fn arch_from_target(name: &str) -> Option<String> {
    name.strip_suffix("-graphyx").map(str::to_string)
}

fn parse(
    root: &Path,
    platform: &str,
    arch: &str,
) -> Result<(BTreeMap<String, String>, i32), String> {
    let dir = root.join("Platforms").join(platform);
    let with_arch = dir.join(format!("Makefile.{arch}.inc"));
    let plain = dir.join("Makefile.inc");
    let path = if with_arch.is_file() {
        with_arch
    } else if plain.is_file() {
        plain
    } else {
        return Err(format!(
            "error: forge libc-features: unable to open {} nor {}",
            with_arch.display(),
            plain.display()
        ));
    };
    let text = std::fs::read_to_string(&path).map_err(|e| {
        format!(
            "error: forge libc-features: cannot read {}: {e}",
            path.display()
        )
    })?;
    let mut features: BTreeMap<String, String> = BTreeMap::new();
    let mut skip = 0i32;
    let mut nested = 0i32;
    for line in text.lines() {
        if line.contains('#') {
            continue;
        }
        let bytes = line.as_bytes();
        if bytes.len() >= 6 && &bytes[1..6] == b"endif" {
            if skip > 0 {
                skip -= 1;
            }
            nested -= 1;
        } else if let Some((name, regex)) = if_clause(line) {
            nested += 1;
            let value = if name == "CURRENT_ARCH" {
                Some(arch.to_string())
            } else {
                std::env::var(name).ok()
            };
            if !value.is_some_and(|v| regex_matches(regex, &v)) {
                skip += 1;
            }
        } else if let Some((name, value)) = assignment(line) {
            if skip == 0 {
                if value == '1' {
                    features.insert(name.to_string(), value.to_string());
                } else {
                    features.remove(name);
                }
            }
        }
    }
    Ok((features, nested))
}

fn if_clause(line: &str) -> Option<(&str, &str)> {
    let rest = line.strip_prefix(".if")?;
    if !rest.chars().next().is_some_and(char::is_whitespace) {
        return None;
    }
    let mut words = rest.split_whitespace();
    Some((words.next()?, words.next()?))
}

fn assignment(line: &str) -> Option<(&str, char)> {
    let rest = line.trim_start();
    let eq = rest.find('=')?;
    let name = rest[..eq].trim_end();
    if name.is_empty() || name.chars().any(|c| c == '=' || c == ' ') {
        return None;
    }
    let value = rest[eq + 1..].trim_start().chars().next()?;
    if !value.is_ascii_digit() {
        return None;
    }
    Some((name, value))
}

fn regex_matches(pattern: &str, value: &str) -> bool {
    pattern.split('|').any(|alt| {
        let anchored_start = alt.starts_with('^');
        let anchored_end = alt.ends_with('$');
        let alt = alt.trim_start_matches('^').trim_end_matches('$');
        let pat: Vec<char> = alt.chars().collect();
        let val: Vec<char> = value.chars().collect();
        if anchored_start && anchored_end {
            match_here(&pat, &val)
        } else if anchored_start {
            (0..=val.len()).any(|end| match_here(&pat, &val[..end]))
        } else if anchored_end {
            (0..=val.len()).any(|start| match_here(&pat, &val[start..]))
        } else {
            (0..=val.len())
                .any(|start| (start..=val.len()).any(|end| match_here(&pat, &val[start..end])))
        }
    })
}

fn match_here(pat: &[char], value: &[char]) -> bool {
    if pat.is_empty() {
        return value.is_empty();
    }
    if pat.len() >= 2 && pat[1] == '*' {
        if match_here(&pat[2..], value) {
            return true;
        }
        if let Some(first) = value.first() {
            if pat[0] == '.' || pat[0] == *first {
                return match_here(pat, &value[1..]);
            }
        }
        return false;
    }
    let Some(first) = value.first() else {
        return false;
    };
    (pat[0] == '.' || pat[0] == '?' || pat[0] == *first) && match_here(&pat[1..], &value[1..])
}

fn short_arch(arch: &str) -> String {
    let chars: Vec<char> = arch.chars().collect();
    let mut out = String::new();
    let mut i = 0;
    while i < chars.len() {
        if chars[i..].starts_with(&['a', 'r', 'm', '6', '4']) {
            out.push_str("arm64");
            i += 5;
            while i < chars.len()
                && (chars[i] == '_' || chars[i].is_ascii_lowercase() || chars[i].is_ascii_digit())
            {
                i += 1;
            }
        } else if chars[i..].starts_with(&['a', 'r', 'm', 'v']) {
            let mut j = i + 4;
            let digits = j;
            while j < chars.len() && chars[j].is_ascii_digit() {
                j += 1;
            }
            if j > digits {
                if j < chars.len() && chars[j].is_ascii_lowercase() {
                    j += 1;
                }
                out.push_str("arm");
                i = j;
            } else {
                out.push(chars[i]);
                i += 1;
            }
        } else {
            out.push(chars[i]);
            i += 1;
        }
    }
    out
}

fn flag(out: &mut String, features: &BTreeMap<String, String>, feature: &str, name: &str) {
    if features.contains_key(feature) {
        out.push_str(&format!("#define {name} 1\n"));
    } else {
        out.push_str(&format!("/* #undef {name} */\n"));
    }
}

fn mismatch(out: &mut String, features: &BTreeMap<String, String>, feature: &str, name: &str) {
    if features.contains_key(feature) {
        out.push_str(&format!(
            "#if !{name}\n#  error Feature mismatch: {name} == 0\n#endif /* !{name} */\n"
        ));
    } else {
        out.push_str(&format!(
            "#if {name}\n#  error Feature mismatch: {name} == 1\n#endif /* {name} */\n"
        ));
    }
}

fn header(arch: &str, features: &BTreeMap<String, String>) -> String {
    let mut out = String::new();
    out.push_str("#ifndef _LIBC_FEATURES_H_\n#define _LIBC_FEATURES_H_\n\n");
    out.push_str(&format!(
        "#if !defined(__{}__)\n#error Mismatched libc-features.h architecture\n#endif\n\n",
        short_arch(arch)
    ));
    flag(
        &mut out,
        features,
        "FEATURE_LEGACY_RUNE_APIS",
        "UNIFDEF_LEGACY_RUNE_APIS",
    );
    flag(
        &mut out,
        features,
        "FEATURE_LEGACY_CRT1_ENVIRON",
        "LEGACY_CRT1_ENVIRON",
    );
    flag(
        &mut out,
        features,
        "FEATURE_LEGACY_UTMP_APIS",
        "UNIFDEF_LEGACY_UTMP_APIS",
    );
    mismatch(
        &mut out,
        features,
        "FEATURE_ONLY_1050_VARIANTS",
        "__DARWIN_ONLY_VERS_1050",
    );
    mismatch(
        &mut out,
        features,
        "FEATURE_ONLY_UNIX_CONFORMANCE",
        "__DARWIN_ONLY_UNIX_CONFORMANCE",
    );
    mismatch(
        &mut out,
        features,
        "FEATURE_ONLY_64_BIT_INO_T",
        "__DARWIN_ONLY_64_BIT_INO_T",
    );
    flag(
        &mut out,
        features,
        "FEATURE_PATCH_3417676",
        "__APPLE_PR3417676_HACK__",
    );
    flag(&mut out, features, "FEATURE_PLOCKSTAT", "PLOCKSTAT");
    flag(
        &mut out,
        features,
        "FEATURE_TIMEZONE_CHANGE_NOTIFICATION",
        "NOTIFY_TZ",
    );
    flag(
        &mut out,
        features,
        "FEATURE_SMALL_STDIOBUF",
        "FEATURE_SMALL_STDIOBUF",
    );
    flag(&mut out, features, "FEATURE_XPRINTF_PERF", "XPRINTF_PERF");
    flag(
        &mut out,
        features,
        "FEATURE_SIGNAL_RESTRICTION",
        "FEATURE_SIGNAL_RESTRICTION",
    );
    out.push_str("#endif // _LIBC_FEATURES_H_\n");
    out
}

fn write_if_changed(path: &Path, text: &str) -> Result<(), String> {
    if let Ok(old) = std::fs::read_to_string(path) {
        if old == text {
            return Ok(());
        }
    }
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir).map_err(|e| {
            format!(
                "error: forge libc-features: cannot create {}: {e}",
                dir.display()
            )
        })?;
    }
    std::fs::write(path, text).map_err(|e| {
        format!(
            "error: forge libc-features: cannot write {}: {e}",
            path.display()
        )
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(tag: &str) -> std::path::PathBuf {
        let root =
            std::env::temp_dir().join(format!("forge-libc-features-{tag}-{}", std::process::id()));
        let platform = root.join("Platforms/macosx");
        std::fs::create_dir_all(&platform).expect("mkdir");
        std::fs::write(
            platform.join("Makefile.inc"),
            "# a comment\n\
             FEATURE_LEGACY_64_APIS = 1\n\
             FEATURE_LEGACY_RUNE_APIS = 1\n\
             FEATURE_LEGACY_RUNE_APIS = 0\n\
             FEATURE_LEGACY_UTMP_APIS = 1\n\
             FEATURE_ONLY_1050_VARIANTS = 1\n\
             FEATURE_PLOCKSTAT = 1\n\
             FEATURE_PATCH_3417676 = 1\n\
             FEATURE_TIMEZONE_CHANGE_NOTIFICATION = 1\n\
             FEATURE_SMALL_STDIOBUF = 1\n\
             FEATURE_XPRINTF_PERF = 0\n",
        )
        .expect("write");
        std::fs::write(
            platform.join("Makefile.arm64.inc"),
            "FEATURE_LEGACY_CRT1_ENVIRON = 1\nFEATURE_PLOCKSTAT = 1\n",
        )
        .expect("write");
        std::fs::write(
            platform.join("Makefile.riscv64.inc"),
            ".if CURRENT_ARCH riscv\nFEATURE_PLOCKSTAT = 1\n",
        )
        .expect("write");
        root
    }

    fn call(root: &Path, out: &Path, arch: &str) -> Result<(), String> {
        run(&[
            "--arch".to_string(),
            arch.to_string(),
            root.display().to_string(),
            "macosx".to_string(),
            out.display().to_string(),
        ])
    }

    #[test]
    fn a_fixture_makefile_becomes_the_header_for_the_architecture() {
        let root = fixture("header");
        let out = root.join("gen/libc-features.h");
        call(&root, &out, "x86_64").expect("header");
        let text = std::fs::read_to_string(&out).expect("read");
        assert!(text.starts_with(
            "#ifndef _LIBC_FEATURES_H_\n#define _LIBC_FEATURES_H_\n\n\
             #if !defined(__x86_64__)\n#error Mismatched libc-features.h architecture\n#endif\n\n"
        ));
        assert!(text.ends_with("#endif // _LIBC_FEATURES_H_\n"));
        // 7 preamble lines + 3 single flags, 3 three-line mismatch blocks and
        // 6 single flags + the closing #endif.
        let preamble = 7;
        let blocks = 3 + 3 * 3 + 6;
        assert_eq!(text.lines().count(), preamble + blocks + 1);
        assert!(text.contains("/* #undef UNIFDEF_LEGACY_RUNE_APIS */\n"));
        assert!(text.contains("/* #undef LEGACY_CRT1_ENVIRON */\n"));
        assert!(text.contains("#define UNIFDEF_LEGACY_UTMP_APIS 1\n"));
        assert!(text.contains("#if !__DARWIN_ONLY_VERS_1050\n"));
        assert!(text.contains("#if __DARWIN_ONLY_UNIX_CONFORMANCE\n"));
        assert!(text.contains("#if __DARWIN_ONLY_64_BIT_INO_T\n"));
        assert!(text.contains("#define __APPLE_PR3417676_HACK__ 1\n"));
        assert!(text.contains("#define PLOCKSTAT 1\n"));
        assert!(text.contains("#define NOTIFY_TZ 1\n"));
        assert!(text.contains("#define FEATURE_SMALL_STDIOBUF 1\n"));
        assert!(text.contains("/* #undef XPRINTF_PERF */\n"));
        assert!(text.contains("/* #undef FEATURE_SIGNAL_RESTRICTION */\n"));
        // _LIBC_FEATURES_H_ plus the five features the fixture turned on.
        assert_eq!(text.matches("#define ").count(), 1 + 5, "{text}");
        assert_eq!(text.matches("/* #undef ").count(), 4, "{text}");
    }

    #[test]
    fn an_architecture_makefile_replaces_the_plain_one() {
        let root = fixture("arch");
        let out = root.join("gen/arm64/libc-features.h");
        call(&root, &out, "arm64").expect("header");
        let text = std::fs::read_to_string(&out).expect("read");
        assert!(text.contains("#if !defined(__arm64__)\n"));
        assert!(text.contains("#define LEGACY_CRT1_ENVIRON 1\n"));
        assert!(text.contains("#define PLOCKSTAT 1\n"));
        assert!(text.contains("/* #undef UNIFDEF_LEGACY_UTMP_APIS */\n"));
        assert_eq!(short_arch("arm64e"), "arm64");
        assert_eq!(short_arch("armv7s"), "arm");
        assert_eq!(short_arch("x86_64"), "x86_64");
        assert_eq!(
            arch_from_target("x86_64-graphyx").as_deref(),
            Some("x86_64")
        );
        assert_eq!(arch_from_target("build"), None);
    }

    #[test]
    fn an_unbalanced_if_is_an_error() {
        let root = fixture("nested");
        let out = root.join("gen/libc-features.h");
        let err = call(&root, &out, "riscv64").expect_err("unbalanced");
        assert!(err.contains("Unbalanced .if/.endif directive"), "{err}");
    }

    #[test]
    fn bash_and_unifdef_modes_report_the_features() {
        let root = fixture("modes");
        let out = root.join("unused");
        let args = |flag: &str| {
            vec![
                "--arch".to_string(),
                "x86_64".to_string(),
                flag.to_string(),
                root.display().to_string(),
                "macosx".to_string(),
                out.display().to_string(),
            ]
        };
        assert!(run(&args("--bash")).is_ok());
        assert!(run(&args("--unifdef")).is_ok());
        assert!(regex_matches("x86_64|arm64", "x86_64"));
        assert!(!regex_matches("x86_64|arm64", "riscv64"));
        assert!(regex_matches("^x86.*$", "x86_64-graphyx"));
        assert!(regex_matches("x86.*", "x86_64-graphyx"));
    }
}
