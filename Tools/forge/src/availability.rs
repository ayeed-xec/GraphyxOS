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

//! `forge availability`: the headers of Apple's AvailabilityVersions project.
//!
//! `Availability.h`, `AvailabilityVersions.h`, `os/availability.h` and the
//! version tables dyld reads are not in that project as headers. They are
//! templates, and a line such as `// @@AVAILABILITY_VERSION_DEFINES()@@` in
//! one is replaced by text written from `availability.dsl`, the table of
//! every platform's releases. Apple's generator for that is the Python script
//! `availability`, which cannot run in this tree's build (ADR-17 keeps the
//! interpreter out). This file is a port of its `--preprocess` mode, so it
//! carries the project's licence (ADR-39).
//!
//! The port keeps what the script writes, oddities included: the release
//! order check compares the three numbers of a version one at a time, and an
//! argument keeps the space a template wrote before it.

use std::collections::BTreeMap;
use std::path::Path;

const USAGE: &str = "usage: forge availability preprocess <availability.dsl> <template> <out>";

/// The script stamps its macro names with a checksum of the name of the build
/// that wrote the headers, so that two SDKs' headers cannot be mixed. Apple's
/// build never passes that name to the step that writes headers, so the
/// headers carry the checksum of the script's default.
const AV_VERSION: &str = "Local";

pub fn run(args: &[String]) -> Result<(), String> {
    match args {
        [mode, dsl, template, out] if mode == "preprocess" => {
            let table = Table::parse(&read(dsl)?)
                .map_err(|e| format!("error: forge availability: {dsl}: {e}"))?;
            let text = preprocess(&table, &read(template)?)
                .map_err(|e| format!("error: forge availability: {template}: {e}"))?;
            let out = Path::new(out);
            if let Some(dir) = out.parent() {
                std::fs::create_dir_all(dir).map_err(|e| {
                    format!(
                        "error: forge availability: cannot create {}: {e}",
                        dir.display()
                    )
                })?;
            }
            std::fs::write(out, text).map_err(|e| {
                format!(
                    "error: forge availability: cannot write {}: {e}",
                    out.display()
                )
            })
        }
        _ => Err(USAGE.to_string()),
    }
}

fn read(path: &str) -> Result<String, String> {
    std::fs::read_to_string(path)
        .map_err(|e| format!("error: forge availability: cannot read {path}: {e}"))
}

macro_rules! put {
    ($out:expr, $($arg:tt)*) => { $out.push_str(&format!($($arg)*)) };
}

#[derive(Clone, Debug, PartialEq)]
struct Version {
    text: String,
    major: u32,
    minor: u32,
    revision: u32,
}

impl Version {
    /// `major.minor` or `major.minor.revision`.
    fn parse(text: &str) -> Result<Version, String> {
        let bad = || format!("'{text}' is not a version (major.minor or major.minor.revision)");
        let numbers: Vec<u32> = text
            .split('.')
            .map(|n| {
                if n.is_empty() || !n.bytes().all(|b| b.is_ascii_digit()) {
                    return Err(bad());
                }
                n.parse().map_err(|_| bad())
            })
            .collect::<Result<_, _>>()?;
        let (major, minor, revision) = match numbers.as_slice() {
            [major, minor] => (*major, *minor, 0),
            [major, minor, revision] => (*major, *minor, *revision),
            _ => return Err(bad()),
        };
        Ok(Version {
            text: text.to_string(),
            major,
            minor,
            revision,
        })
    }

    fn hex(&self) -> String {
        format!(
            "0x00{:02x}{:02x}{:02x}",
            self.major, self.minor, self.revision
        )
    }

    /// The value of `hex()` read back as a number, which is what a template's
    /// `minVersion` and `maxVersion` are compared with.
    fn number(&self) -> u64 {
        u64::from_str_radix(&self.hex()[2..], 16).unwrap_or(u64::MAX)
    }

    /// The value of a `__MAC_10_4`-style define. macOS before 10.10 is
    /// written with one digit for the minor number and one for the revision.
    fn decimal(&self, short: bool) -> String {
        let digits = if short && self.major == 10 && self.minor <= 9 {
            format!("{}{}{}", self.major, self.minor, self.revision)
        } else {
            format!("{}{:02}{:02}", self.major, self.minor, self.revision)
        };
        format!("{digits:>6}")
    }

    fn symbol(&self) -> String {
        if self.revision != 0 {
            format!("{}_{}_{}", self.major, self.minor, self.revision)
        } else {
            format!("{}_{}", self.major, self.minor)
        }
    }

    /// The script's `__lt__`: true unless one of the three numbers is greater
    /// than the other version's. It is not an ordering (10.9 and 9.10 are each
    /// "not less" than the other), and the table is checked with it as it is.
    fn lt(&self, other: &Version) -> bool {
        !(self.major > other.major || self.minor > other.minor || self.revision > other.revision)
    }
}

struct Variant {
    name: String,
    deprecation_name: String,
    availability_aliases: Vec<String>,
}

struct Platform {
    name: String,
    stylized_name: String,
    deprecation_name: String,
    min_max_name: String,
    define_prefix: String,
    platform_define: String,
    dyld_version_name: String,
    versions: Vec<Version>,
    variants: Vec<Variant>,
    availability_aliases: Vec<String>,
    ios_compatibility: Option<Version>,
    versioned: bool,
    short_version_numbers: bool,
    bleached: bool,
    target_os_name: String,
    legacy_environment_defines: bool,
    mid_version_alias: bool,
}

struct Set {
    name: String,
    version: Version,
    /// The newest release of each versioned platform when the set was named.
    platforms: Vec<(String, Version)>,
}

struct Table {
    platforms: Vec<Platform>,
    sets: Vec<Set>,
}

/// The words of a table line or the arguments of a directive: `k=v` is an
/// option, and the rest are taken by position.
#[derive(Default)]
struct Words<'a> {
    positional: Vec<&'a str>,
    options: BTreeMap<&'a str, &'a str>,
}

impl<'a> Words<'a> {
    fn option(&self, key: &str) -> Option<&'a str> {
        self.options.get(key).copied()
    }

    /// An option given as `-key`, or as `key=` with any value.
    fn flag(&self, key: &str) -> bool {
        self.option(key).is_some_and(|v| !v.is_empty())
    }

    fn list(&self, key: &str) -> Vec<String> {
        self.option(key)
            .map(|v| v.split(',').map(str::to_string).collect())
            .unwrap_or_default()
    }

    fn exactly<const N: usize>(&self, what: &str) -> Result<[&'a str; N], String> {
        <[&str; N]>::try_from(self.positional.as_slice())
            .map_err(|_| format!("{what} takes {N} arguments, not {}", self.positional.len()))
    }
}

impl Table {
    fn parse(text: &str) -> Result<Table, String> {
        let mut table = Table {
            platforms: Vec::new(),
            sets: Vec::new(),
        };
        for (number, raw) in text.lines().enumerate() {
            let line = raw.trim().split('#').next().unwrap_or("");
            let mut parts = line.split_whitespace();
            let Some(command) = parts.next() else {
                continue;
            };
            let mut words = Words::default();
            for part in parts {
                if let Some((key, value)) = part.split_once('=') {
                    words.options.insert(key, value);
                } else if let Some(key) = part.strip_prefix('-') {
                    words.options.insert(key, "True");
                } else {
                    words.positional.push(part);
                }
            }
            table
                .line(command, &words)
                .map_err(|e| format!("line {}: {e}", number + 1))?;
        }
        Ok(table)
    }

    fn line(&mut self, command: &str, words: &Words) -> Result<(), String> {
        match command {
            "platform" => {
                let [name, stylized, macro_name] = words.exactly("platform")?;
                let or =
                    |key: &str, default: &str| words.option(key).unwrap_or(default).to_string();
                let platform = Platform {
                    name: name.to_string(),
                    stylized_name: stylized.to_string(),
                    deprecation_name: or("availability_deprecation_define_name", macro_name),
                    min_max_name: or("min_max_define_name", macro_name),
                    define_prefix: format!("__{}_", or("version_define_name", macro_name)),
                    platform_define: format!("PLATFORM_{}", or("platform_define_name", macro_name)),
                    dyld_version_name: format!(
                        "DYLD_{}_VERSION_",
                        or("dyld_version_define_name", macro_name)
                    ),
                    versions: Vec::new(),
                    variants: Vec::new(),
                    availability_aliases: words.list("availability_aliases"),
                    ios_compatibility: words
                        .option("ios_implicit_min")
                        .map(Version::parse)
                        .transpose()?,
                    versioned: !words.flag("unversioned"),
                    short_version_numbers: words.flag("short_version_numbers"),
                    bleached: words.flag("bleached"),
                    target_os_name: or("target_os_name", name),
                    legacy_environment_defines: words.flag("supports_legacy_environment_defines"),
                    mid_version_alias: false,
                };
                // Naming a platform again replaces it and keeps its place.
                match self.platforms.iter_mut().find(|p| p.name == name) {
                    Some(old) => *old = platform,
                    None => self.platforms.push(platform),
                }
                Ok(())
            }
            "variant" => {
                let [platform, name, macro_name] = words.exactly("variant")?;
                self.platform_mut(platform)?.variants.push(Variant {
                    name: name.to_string(),
                    deprecation_name: macro_name.to_string(),
                    availability_aliases: words.list("availability_aliases"),
                });
                Ok(())
            }
            "version" => {
                let [platform, version] = words.exactly("version")?;
                let version = Version::parse(version)?;
                let alias = words
                    .option("alias_version")
                    .map(Version::parse)
                    .transpose()?;
                let platform = self.platform_mut(platform)?;
                platform.mid_version_alias = alias.is_some();
                let ordered = match alias {
                    Some(alias) if version.lt(&alias) => vec![version, alias],
                    Some(alias) => vec![alias, version],
                    None => vec![version],
                };
                for version in ordered {
                    if platform
                        .versions
                        .last()
                        .is_some_and(|last| version.lt(last))
                    {
                        return Err(format!(
                            "out of order version {} for platform {}",
                            version.text, platform.name
                        ));
                    }
                    platform.versions.push(version);
                }
                Ok(())
            }
            "set" => {
                // The third word is the Darwin version of the set; the script
                // reads it only to stop at a given kernel release.
                let [name, version, _darwin] = words.exactly("set")?;
                let mut platforms = Vec::new();
                for platform in self.platforms.iter().filter(|p| p.versioned) {
                    let back = if platform.mid_version_alias { 2 } else { 1 };
                    let newest = platform
                        .versions
                        .len()
                        .checked_sub(back)
                        .map(|i| platform.versions[i].clone())
                        .ok_or_else(|| {
                            format!(
                                "set {name} comes before the first version of platform {}",
                                platform.name
                            )
                        })?;
                    platforms.push((platform.name.clone(), newest));
                }
                self.sets.push(Set {
                    name: name.to_string(),
                    version: Version::parse(version)?,
                    platforms,
                });
                Ok(())
            }
            _ => Err(format!(
                "unknown word '{command}' (a line is platform, variant, version or set)"
            )),
        }
    }

    fn platform_mut(&mut self, name: &str) -> Result<&mut Platform, String> {
        self.platforms
            .iter_mut()
            .find(|p| p.name == name)
            .ok_or_else(|| format!("unknown platform \"{name}\""))
    }

    fn platform(&self, name: &str) -> Result<&Platform, String> {
        self.platforms
            .iter()
            .find(|p| p.name == name)
            .ok_or_else(|| format!("unknown platform \"{name}\""))
    }

    /// Every platform and every variant of one takes an argument of the
    /// `API_AVAILABLE(...)` family of macros.
    fn macro_arguments(&self) -> usize {
        self.platforms.iter().map(|p| 1 + p.variants.len()).sum()
    }
}

/// zlib's Adler-32, which the script uses for the checksum of `AV_VERSION`.
fn adler32(bytes: &[u8]) -> u32 {
    let (mut a, mut b) = (1u32, 0u32);
    for byte in bytes {
        a = (a + u32::from(*byte)) % 65521;
        b = (b + a) % 65521;
    }
    (b << 16) | a
}

/// A number as a template writes it: `0x000B0000` or decimal.
fn number(text: &str) -> Result<u64, String> {
    let parsed = match text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        Some(hex) => u64::from_str_radix(hex, 16),
        None => text.parse(),
    };
    parsed.map_err(|_| format!("'{text}' is not a number"))
}

/// The name and arguments of a line that is a directive: `#` or `//`, white
/// space, then `@@NAME(arguments)@@`. Anything may follow on the line.
fn directive(line: &str) -> Option<(&str, &str)> {
    let rest = line.strip_prefix('#').or_else(|| line.strip_prefix("//"))?;
    let body = rest.trim_start();
    if body.len() == rest.len() {
        return None;
    }
    let body = body.strip_prefix("@@")?;
    let body = body.split('\n').next().unwrap_or("");
    let close = body.rfind(")@@")?;
    let open = body[..close].rfind('(')?;
    Some((&body[..open], &body[open + 1..close]))
}

fn preprocess(table: &Table, template: &str) -> Result<String, String> {
    let mut out = String::new();
    for (number, line) in template.split_inclusive('\n').enumerate() {
        match directive(line) {
            Some((name, arguments)) => expand(table, name, arguments, &mut out)
                .map_err(|e| format!("line {}: {e}", number + 1))?,
            None => out.push_str(line),
        }
    }
    Ok(out)
}

fn expand(table: &Table, name: &str, arguments: &str, out: &mut String) -> Result<(), String> {
    let mut words = Words::default();
    if !arguments.is_empty() {
        for argument in arguments.split(',') {
            match argument.split_once('=') {
                Some((key, value)) => {
                    words.options.insert(key, value);
                }
                None => words.positional.push(argument),
            }
        }
    }
    let hash = adler32(AV_VERSION.as_bytes());
    match name {
        "AVAILABILITY_DEFINES" => {
            let [] = words.exactly(name)?;
            for platform in &table.platforms {
                if platform.bleached {
                    out.push_str("#ifndef __APPLE_BLEACH_SDK__\n");
                }
                let names = std::iter::once(&platform.deprecation_name)
                    .chain(platform.variants.iter().map(|v| &v.deprecation_name));
                for name in names {
                    put!(out, "#ifndef __API_TO_BE_DEPRECATED_{name}\n");
                    put!(out, "#define __API_TO_BE_DEPRECATED_{name} 100000\n");
                    out.push_str("#endif\n");
                }
                if platform.bleached {
                    out.push_str("#endif /* __APPLE_BLEACH_SDK__ */\n");
                }
                out.push('\n');
            }
        }
        "AVAILABILITY_VERSION_DEFINES" => {
            let [] = words.exactly(name)?;
            for platform in &table.platforms {
                let prefix = &platform.define_prefix;
                for version in &platform.versions {
                    let define = format!("{prefix}{}", version.symbol());
                    let value = version.decimal(platform.short_version_numbers);
                    put!(out, "#define {define:<48}{value}\n");
                }
                put!(out, "/* {prefix}_NA is not defined to a value but is used as a token by macros to indicate that the API is unavailable */\n\n");
            }
        }
        "AVAILABILITY_MIN_MAX_DEFINES" => {
            let [] = words.exactly(name)?;
            for platform in table.platforms.iter().filter(|p| p.versioned) {
                min_max_defines(platform, out)?;
            }
        }
        "AVAILABILITY_PLATFORM_DEFINES" => {
            let [] = words.exactly(name)?;
            out.push_str("#if defined(__has_feature) && defined(__has_attribute)\n");
            out.push_str(" #if __has_attribute(availability)\n");
            for platform in &table.platforms {
                if platform.bleached {
                    out.push_str("#ifndef __APPLE_BLEACH_SDK__\n");
                }
                let versioned = platform.versioned;
                platform_defines(&platform.name, &platform.name, versioned, out);
                for alias in &platform.availability_aliases {
                    platform_defines(alias, &platform.name, versioned, out);
                }
                for variant in &platform.variants {
                    platform_defines(&variant.name, &variant.name, versioned, out);
                    for alias in &variant.availability_aliases {
                        platform_defines(alias, &variant.name, versioned, out);
                    }
                }
                if platform.bleached {
                    out.push_str("#endif /* __APPLE_BLEACH_SDK__ */\n");
                }
            }
            out.push_str(" #endif /* __has_attribute(availability) */\n");
            out.push_str("#endif /* defined(__has_feature) && defined(__has_attribute) */\n");
        }
        "AVAILABILITY_MACRO_IMPL" => {
            let [prefix, dispatcher] = words.exactly(name)?;
            let count = table.macro_arguments();
            let fixed = words.list("args");
            let fixed_prefix = words
                .option("args")
                .map(|a| format!("{a},"))
                .unwrap_or_default();
            let mut given: Vec<String> = Vec::new();
            for i in 0..count {
                given.push(format!("arg{i}"));
                let calls: Vec<String> = given
                    .iter()
                    .map(|x| format!("{dispatcher}({fixed_prefix}{x})"))
                    .collect();
                put!(
                    out,
                    "    #define {prefix}{i}({fixed_prefix}{}) {}\n",
                    given.join(","),
                    calls.join(" ")
                );
            }
            let places: Vec<String> = (0..count + fixed.len()).map(|x| format!("_{x}")).collect();
            put!(
                out,
                "    #define {prefix}_GET_MACRO_{hash}({},NAME,...) NAME\n",
                places.join(",")
            );
        }
        "AVAILABILITY_MACRO_INTERFACE" => {
            let [macro_name, implementation] = words.exactly(name)?;
            let count = table.macro_arguments();
            let mut choices: Vec<String> = (0..count)
                .rev()
                .map(|x| format!("{implementation}{x}"))
                .collect();
            if let Some(extra) = words.option("argCount") {
                let extra = usize::try_from(number(extra)?).map_err(|e| e.to_string())?;
                choices.extend(std::iter::repeat_n("0".to_string(), extra));
            }
            let get = format!(
                "{implementation}_GET_MACRO_{hash}(__VA_ARGS__,{},0)(__VA_ARGS__)",
                choices.join(",")
            );
            if words.option("scoped_availablity") == Some("TRUE") {
                put!(
                    out,
                    "    #define {macro_name}_BEGIN(...) _Pragma(\"clang attribute push\") {get}\n"
                );
                put!(
                    out,
                    "    #define {macro_name}_END _Pragma(\"clang attribute pop\")\n"
                );
            } else {
                put!(out, "    #define {macro_name}(...) {get}\n");
            }
        }
        "ALIAS_VERSION_MACROS" => {
            let [platform, new_name, old_name] = words.exactly(name)?;
            let min = words
                .option("minVersion")
                .map(number)
                .transpose()?
                .unwrap_or(0);
            let max = words
                .option("maxVersion")
                .map(number)
                .transpose()?
                .unwrap_or(0xFFFF_FFFF);
            for version in &table.platform(platform)?.versions {
                if version.number() < min || version.number() >= max {
                    continue;
                }
                let define = format!("{new_name}{}", version.symbol());
                put!(out, "#define {define:<48} {old_name}{}\n", version.symbol());
            }
        }
        "VERSION_MAP" => {
            let [] = words.exactly(name)?;
            version_map(table, out);
        }
        "DYLD_HEADER_VERSIONS" => {
            let [] = words.exactly(name)?;
            dyld_header_versions(table, out);
        }
        _ => return Err(format!("unknown directive @@{name}()@@")),
    }
    Ok(())
}

fn min_max_defines(platform: &Platform, out: &mut String) -> Result<(), String> {
    let name = &platform.min_max_name;
    let newest = platform
        .versions
        .last()
        .ok_or_else(|| format!("platform {} has no version", platform.name))?;
    let max = format!("{}{}", platform.define_prefix, newest.symbol());
    let ios = platform.ios_compatibility.as_ref().map(|v| {
        format!(
            "#define __IPHONE_OS_VERSION_MIN_REQUIRED __IPHONE_{}\n",
            v.symbol()
        )
    });
    let note = "/* for compatibility with existing code.  New code should use platform specific checks */\n";
    if platform.bleached {
        out.push_str("#ifndef __APPLE_BLEACH_SDK__\n");
    }
    put!(out, "#ifndef __{name}_VERSION_MIN_REQUIRED\n");
    out.push_str("    #if defined(__has_builtin)\n");
    out.push_str("        #if __has_builtin(__is_target_os)\n");
    put!(
        out,
        "            #if __is_target_os({})\n",
        platform.target_os_name
    );
    let deep = " ".repeat(16);
    put!(
        out,
        "{deep}#define __{name}_VERSION_MIN_REQUIRED __ENVIRONMENT_OS_VERSION_MIN_REQUIRED__\n"
    );
    put!(out, "{deep}#define __{name}_VERSION_MAX_ALLOWED {max}\n");
    if let Some(ios) = &ios {
        put!(out, "{deep}{note}{deep}{ios}");
    }
    out.push_str("            #endif\n");
    if platform.legacy_environment_defines {
        let deep = " ".repeat(12);
        put!(
            out,
            "        #elif  __ENVIRONMENT_{name}_VERSION_MIN_REQUIRED__ \n"
        );
        put!(out, "{deep}#define __{name}_VERSION_MIN_REQUIRED __ENVIRONMENT_{name}_VERSION_MIN_REQUIRED__\n");
        put!(out, "{deep}#define __{name}_VERSION_MAX_ALLOWED {max}\n");
        if let Some(ios) = &ios {
            put!(out, "{deep}{note}{deep}{ios}");
        }
    }
    out.push_str("        #endif /* __has_builtin(__is_target_os) */\n");
    out.push_str("    #endif /* defined(__has_builtin) */\n");
    put!(out, "#endif /* __{name}_VERSION_MIN_REQUIRED */\n");
    if platform.bleached {
        out.push_str("#endif /* __APPLE_BLEACH_SDK__ */\n");
    }
    out.push('\n');
    Ok(())
}

fn platform_defines(shown: &str, real: &str, versioned: bool, out: &mut String) {
    if versioned {
        put!(
            out,
            "   #define __API_AVAILABLE_PLATFORM_{shown}(x) {real},introduced=x\n"
        );
        put!(
            out,
            "   #define __API_DEPRECATED_PLATFORM_{shown}(x,y) {real},introduced=x,deprecated=y\n"
        );
        put!(out, "   #define __API_OBSOLETED_PLATFORM_{shown}(x,y,z) {real},introduced=x,deprecated=y,obsoleted=z\n");
    }
    put!(
        out,
        "   #define __API_UNAVAILABLE_PLATFORM_{shown} {real},unavailable\n"
    );
}

fn version_map(table: &Table, out: &mut String) {
    let fields: Vec<String> = table
        .platforms
        .iter()
        .map(|p| format!("    uint32_t {} = 0;", p.name))
        .collect();
    let sets: Vec<String> = table
        .sets
        .iter()
        .map(|set| {
            let mut members: Vec<String> = set
                .platforms
                .iter()
                .map(|(os, version)| format!(".{os} = {}", version.hex()))
                .collect();
            members.sort();
            format!(
                "\t{{ .set = {}, {} }}",
                set.version.hex(),
                members.join(", ")
            )
        })
        .collect();
    out.push_str("\n#include <set>\n#include <array>\nnamespace dyld3 {\n");
    out.push_str("struct __attribute__((visibility(\"hidden\"))) VersionSetEntry {\n");
    out.push_str("    uint32_t set = 0;\n");
    put!(out, "{}\n", fields.join("\n"));
    out.push_str("    bool operator<(const uint32_t& other) const {\n");
    out.push_str("        return set < other;\n    }\n};\n\n");
    put!(
        out,
        "static const std::array<VersionSetEntry, {}> sVersionMap = {{{{\n{}\n}}}};\n}};\n",
        sets.len(),
        sets.join(",\n")
    );
}

fn dyld_header_versions(table: &Table, out: &mut String) {
    for platform in &table.platforms {
        for version in &platform.versions {
            let define = format!("{}{}", platform.dyld_version_name, version.symbol());
            put!(out, "#define {define:<48}{}\n", version.hex());
        }
        out.push('\n');
    }
    for set in &table.sets {
        let mut members: Vec<String> = set
            .platforms
            .iter()
            .map(|(os, version)| format!("{os} {}", version.text))
            .collect();
        members.sort();
        put!(
            out,
            "// dyld_{}_os_versions => {}\n",
            set.name,
            members.join(" / ")
        );
        let define = format!("#define dyld_{}_os_versions", set.name);
        put!(
            out,
            "{define:<56}({{ (dyld_build_version_t){{0xffffffff, {}}}; }})\n\n",
            set.version.hex()
        );
    }
    for platform in &table.platforms {
        for version in &platform.versions {
            let symbol = version.symbol();
            let define = format!(
                "#define dyld_platform_version_{}_{symbol}",
                platform.stylized_name
            );
            put!(
                out,
                "{define:<56}({{ (dyld_build_version_t){{{}, {}{symbol}}}; }})\n",
                platform.platform_define,
                platform.dyld_version_name
            );
        }
        out.push('\n');
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const DSL: &str = "\
# a comment
platform    macos    macOS    MACOS    cmd_aliases=macosx,osx dyld_version_define_name=MACOSX min_max_define_name=MAC_OS_X availability_aliases=macosx -short_version_numbers availability_deprecation_define_name=MACOS version_define_name=MAC -supports_legacy_environment_defines
variant     macos    macOSApplicationExtension    MACOSAPPLICATIONEXTENSION
version     macos    10.9
version     macos    10.10.2   # with a revision
platform    ios      iOS      IPHONE   dyld_version_define_name=IOS min_max_define_name=IPHONE_OS platform_define_name=IOS availability_deprecation_define_name=IOS
version     ios      8.0
set         fall_2014    2014.9.1    0.0
platform    bridgeos bridgeOS BRIDGEOS ios_implicit_min=11.0 min_max_define_name=BRIDGE_OS -bleached
version     bridgeos 2.0
version     macos    11.0
set         fall_2020    2020.9.1    20.0.0
";

    fn table() -> Table {
        Table::parse(DSL).expect("the table parses")
    }

    fn expanded(template: &str) -> String {
        preprocess(&table(), template).expect("the template expands")
    }

    /// `#define NAME` padded to the column the script pads to, then the value.
    fn define(name: &str, value: &str) -> String {
        format!("#define {name}{}{value}\n", " ".repeat(48 - name.len()))
    }

    /// The published macOS SDK headers carry this number in the names of
    /// their `_GET_MACRO_` helpers: the Adler-32 of "Local".
    #[test]
    fn the_version_hash_is_the_sdk_one() {
        assert_eq!(adler32(AV_VERSION.as_bytes()), 93_585_900);
    }

    #[test]
    fn versions_are_written_three_ways() {
        let v = Version::parse("10.4.11").unwrap();
        assert_eq!(v.hex(), "0x000a040b");
        assert_eq!(v.number(), 0x000a_040b);
        assert_eq!(v.symbol(), "10_4_11");
        assert_eq!(Version::parse("10.9").unwrap().symbol(), "10_9");
        assert_eq!(Version::parse("10.9").unwrap().decimal(true), "  1090");
        assert_eq!(Version::parse("10.9").unwrap().decimal(false), "100900");
        assert_eq!(Version::parse("10.10.2").unwrap().decimal(true), "101002");
        assert_eq!(Version::parse("8.0").unwrap().decimal(false), " 80000");
        assert_eq!(Version::parse("2014.9.1").unwrap().hex(), "0x007de0901");
        for bad in ["10", "10.", "a.b", "1.2.3.4", ""] {
            assert!(Version::parse(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn a_line_is_a_directive_only_in_a_comment() {
        assert_eq!(directive("// @@A(b,c=d)@@ \n"), Some(("A", "b,c=d")));
        assert_eq!(directive("#  @@A()@@\n"), Some(("A", "")));
        assert_eq!(directive("//@@A()@@\n"), None);
        assert_eq!(directive(" // @@A()@@\n"), None);
        assert_eq!(directive("// A()\n"), None);
    }

    #[test]
    fn version_defines_and_aliases() {
        let text = expanded("a\n// @@AVAILABILITY_VERSION_DEFINES()@@\nz\n");
        let mac = [
            define("__MAC_10_9", "  1090"),
            define("__MAC_10_10_2", "101002"),
            define("__MAC_11_0", "110000"),
        ]
        .concat();
        assert!(
            text.starts_with(&format!("a\n{mac}/* __MAC__NA is not")),
            "{text}"
        );
        assert!(text.contains(&define("__IPHONE_8_0", " 80000")), "{text}");
        assert!(text.contains(&define("__BRIDGEOS_2_0", " 20000")), "{text}");
        assert!(text.ends_with("unavailable */\n\nz\n"), "{text}");
        assert!(text.contains("#define __MAC_10_9                                        1090\n"));

        // The space the template has after the comma stays in the name.
        let text = expanded(
            "// @@ALIAS_VERSION_MACROS(macos, MAC_OS_X_VERSION_,__MAC_,maxVersion=0x000B0000)@@\n\
             // @@ALIAS_VERSION_MACROS(macos,MAC_OS_VERSION_,__MAC_,minVersion=0x000B0000)@@\n",
        );
        assert_eq!(
            text,
            [
                define(" MAC_OS_X_VERSION_10_9", " __MAC_10_9"),
                define(" MAC_OS_X_VERSION_10_10_2", " __MAC_10_10_2"),
                define("MAC_OS_VERSION_11_0", " __MAC_11_0"),
            ]
            .concat()
        );
    }

    #[test]
    fn the_macro_family_counts_platforms_and_variants() {
        // macos and its variant, ios, bridgeos: four arguments.
        let text = expanded("// @@AVAILABILITY_MACRO_IMPL(__API_D,__API_D_ONE,args=msg)@@\n");
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(
            lines,
            [
                "    #define __API_D0(msg,arg0) __API_D_ONE(msg,arg0)",
                "    #define __API_D1(msg,arg0,arg1) __API_D_ONE(msg,arg0) __API_D_ONE(msg,arg1)",
                "    #define __API_D2(msg,arg0,arg1,arg2) __API_D_ONE(msg,arg0) __API_D_ONE(msg,arg1) __API_D_ONE(msg,arg2)",
                "    #define __API_D3(msg,arg0,arg1,arg2,arg3) __API_D_ONE(msg,arg0) __API_D_ONE(msg,arg1) __API_D_ONE(msg,arg2) __API_D_ONE(msg,arg3)",
                "    #define __API_D_GET_MACRO_93585900(_0,_1,_2,_3,_4,NAME,...) NAME",
            ]
        );
        let text = expanded("// @@AVAILABILITY_MACRO_IMPL(__API_U,__API_U_ONE)@@\n");
        assert!(text.starts_with("    #define __API_U0(arg0) __API_U_ONE(arg0)\n"));
        assert!(
            text.ends_with("    #define __API_U_GET_MACRO_93585900(_0,_1,_2,_3,NAME,...) NAME\n")
        );

        let text = expanded(
            "// @@AVAILABILITY_MACRO_INTERFACE(API_DEPRECATED,__API_D,argCount=1)@@\n\
             // @@AVAILABILITY_MACRO_INTERFACE(API_AVAILABLE,__API_A,scoped_availablity=TRUE)@@\n",
        );
        let lines: Vec<&str> = text.lines().collect();
        assert_eq!(
            lines,
            [
                "    #define API_DEPRECATED(...) __API_D_GET_MACRO_93585900(__VA_ARGS__,__API_D3,__API_D2,__API_D1,__API_D0,0,0)(__VA_ARGS__)",
                "    #define API_AVAILABLE_BEGIN(...) _Pragma(\"clang attribute push\") __API_A_GET_MACRO_93585900(__VA_ARGS__,__API_A3,__API_A2,__API_A1,__API_A0,0)(__VA_ARGS__)",
                "    #define API_AVAILABLE_END _Pragma(\"clang attribute pop\")",
            ]
        );
    }

    #[test]
    fn platform_blocks() {
        let text = expanded("// @@AVAILABILITY_DEFINES()@@\n");
        assert!(text.starts_with(
            "#ifndef __API_TO_BE_DEPRECATED_MACOS\n#define __API_TO_BE_DEPRECATED_MACOS 100000\n#endif\n\
             #ifndef __API_TO_BE_DEPRECATED_MACOSAPPLICATIONEXTENSION\n"
        ));
        assert!(text.ends_with(
            "#ifndef __APPLE_BLEACH_SDK__\n#ifndef __API_TO_BE_DEPRECATED_BRIDGEOS\n\
             #define __API_TO_BE_DEPRECATED_BRIDGEOS 100000\n#endif\n#endif /* __APPLE_BLEACH_SDK__ */\n\n"
        ));

        let text = expanded("// @@AVAILABILITY_PLATFORM_DEFINES()@@\n");
        assert!(text.contains("   #define __API_AVAILABLE_PLATFORM_macosx(x) macos,introduced=x\n"));
        assert!(text.contains(
            "   #define __API_UNAVAILABLE_PLATFORM_macOSApplicationExtension macOSApplicationExtension,unavailable\n"
        ));

        let text = expanded("// @@AVAILABILITY_MIN_MAX_DEFINES()@@\n");
        assert!(text.contains("            #if __is_target_os(macos)\n"));
        assert!(
            text.contains("                #define __MAC_OS_X_VERSION_MAX_ALLOWED __MAC_11_0\n")
        );
        assert!(text.contains("        #elif  __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ \n"));
        // ios has no legacy define here, bridgeos has an implicit iOS minimum.
        assert!(!text.contains("__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__"));
        assert!(text.contains(
            "                /* for compatibility with existing code.  New code should use platform specific checks */\n\
             \x20               #define __IPHONE_OS_VERSION_MIN_REQUIRED __IPHONE_11_0\n\
             \x20           #endif\n"
        ), "{text}");
    }

    #[test]
    fn dyld_tables_name_each_set_with_the_releases_it_had() {
        let text = expanded("// @@VERSION_MAP()@@\n");
        assert!(text.contains(
            "    uint32_t set = 0;\n    uint32_t macos = 0;\n    uint32_t ios = 0;\n    uint32_t bridgeos = 0;\n"
        ));
        assert!(text.ends_with(
            "static const std::array<VersionSetEntry, 2> sVersionMap = {{\n\
             \t{ .set = 0x007de0901, .ios = 0x00080000, .macos = 0x000a0a02 },\n\
             \t{ .set = 0x007e40901, .bridgeos = 0x00020000, .ios = 0x00080000, .macos = 0x000b0000 }\n}};\n};\n"
        ), "{text}");

        let text = expanded("// @@DYLD_HEADER_VERSIONS()@@\n");
        assert!(
            text.starts_with(&define("DYLD_MACOSX_VERSION_10_9", "0x000a0900")),
            "{text}"
        );
        assert!(text.contains("// dyld_fall_2014_os_versions => ios 8.0 / macos 10.10.2\n"));
        let pad = |name: &str| format!("{name}{}", " ".repeat(56 - name.len()));
        assert!(
            text.contains(&format!(
                "{}({{ (dyld_build_version_t){{0xffffffff, 0x007de0901}}; }})\n\n",
                pad("#define dyld_fall_2014_os_versions")
            )),
            "{text}"
        );
        assert!(
            text.contains(&format!(
                "{}({{ (dyld_build_version_t){{PLATFORM_IOS, DYLD_IOS_VERSION_8_0}}; }})\n",
                pad("#define dyld_platform_version_iOS_8_0")
            )),
            "{text}"
        );
    }

    #[test]
    fn a_bad_table_or_template_is_refused() {
        let err = |dsl: &str| Table::parse(dsl).err().expect("refused");
        assert!(err("version macos 10.0\n").contains("line 1: unknown platform \"macos\""));
        assert!(err("release macos 10.0\n").contains("unknown word 'release'"));
        assert!(err("platform a A A\nversion a 2.0\nversion a 1.0\n").contains("out of order"));
        assert!(err("platform a A A\nset s 2020.1.1 0.0\n").contains("before the first version"));
        assert!(err("platform a A\n").contains("takes 3 arguments, not 2"));
        let bad = preprocess(&table(), "// @@NO_SUCH()@@\n").unwrap_err();
        assert!(
            bad.contains("line 1: unknown directive @@NO_SUCH()@@"),
            "{bad}"
        );
        let bad = preprocess(&table(), "// @@VERSION_MAP(x)@@\n").unwrap_err();
        assert!(bad.contains("takes 0 arguments, not 1"), "{bad}");
    }
}
