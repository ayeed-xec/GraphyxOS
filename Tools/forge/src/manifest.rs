// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use serde::Deserialize;
use std::collections::BTreeMap;
use std::path::{Component, Path, PathBuf};

/// The kinds `ninja.rs` lays out as a `.app`, `.xpc`, ... bundle (S01, S03).
pub const BUNDLE_KINDS: &[&str] = &["app", "xpc-service", "dext", "plugin", "bundle", "kext"];

pub const KINDS: &[&str] = &[
    "static-lib",
    "dylib",
    "dynamic-linker",
    "framework",
    "executable",
    "app",
    "xpc-service",
    "dext",
    "plugin",
    "bundle",
    "kext",
    "uefi-app",
    "test-kernel",
    "host-tool",
    "data",
    crate::recipe::KIND,
];

pub const STATES: &[&str] = &["working", "incomplete", "experimental"];

const SIGNS: &[&str] = &["adhoc", "none"];

impl Manifest {
    /// Where `sources` are matched, relative to the tree: `source_root`, or
    /// the component's own directory.
    pub fn source_dir(&self) -> PathBuf {
        if self.source_root.is_empty() {
            self.dir.clone()
        } else {
            PathBuf::from(&self.source_root)
        }
    }

    /// A program for the build host: a host tool, or anything whose only
    /// target is `host`. It may include host headers.
    pub fn is_host(&self) -> bool {
        self.kind == "host-tool"
            || (!self.targets.is_empty() && self.targets.iter().all(|t| t == "host"))
    }

    /// Whether `forge build -t <target>` builds this component. An empty
    /// `targets` means every target but `host`, which a component names to
    /// build there; a host tool builds for `host` only (S01).
    pub fn supports(&self, target: &str) -> bool {
        if self.kind == "host-tool" {
            return target == "host";
        }
        if self.targets.is_empty() {
            return target != "host";
        }
        self.targets.iter().any(|t| t == target)
    }
}

#[allow(dead_code)]
#[derive(Debug, Deserialize, Clone)]
#[serde(deny_unknown_fields)]
pub struct Manifest {
    pub name: String,
    pub layer: String,
    pub license: String,
    pub state: String,
    pub kind: String,
    pub sources: Vec<String>,
    #[serde(default)]
    pub source_root: String,
    #[serde(default)]
    pub install_name: String,
    #[serde(default)]
    pub install_path: String,
    #[serde(default)]
    pub current_version: String,
    #[serde(default)]
    pub compatibility_version: String,
    #[serde(default)]
    pub reexports: Vec<String>,
    #[serde(default)]
    pub umbrella: String,
    #[serde(default)]
    pub cargo: String,
    /// What forge does not compile itself: the script, relative to the tree, that
    /// builds a stage-1 tool (S02, ADR-36) or a target's libraries (ADR-565).
    #[serde(default)]
    pub recipe: String,
    /// For kind `upstream`: the files and directories of the tree that the recipe
    /// reads, the VENDORS entries it reads, the dylibs it installs and its other
    /// files (`recipe.rs`).
    #[serde(default)]
    pub recipe_inputs: Vec<String>,
    #[serde(default)]
    pub recipe_vendors: Vec<String>,
    #[serde(default)]
    pub libraries: Vec<String>,
    #[serde(default)]
    pub installs: Vec<String>,
    #[serde(default)]
    pub targets: Vec<String>,
    #[serde(default)]
    pub exports: Exports,
    #[serde(default)]
    pub deps: Deps,
    #[serde(default)]
    pub flags: BTreeMap<String, Flags>,
    /// The optimisation level of the component's compiles for a Darwin target
    /// (Xcode's GCC_OPTIMIZATION_LEVEL): a name from
    /// `Tools/forge/optimize-levels`, or empty for the default (ADR-760).
    #[serde(default)]
    pub optimize: String,
    #[serde(default)]
    pub vendored: Vendored,
    #[serde(default)]
    pub info_plist: String,
    #[serde(default)]
    pub bundle_id: String,
    #[serde(default)]
    pub resources: Vec<String>,
    #[serde(default)]
    pub entitlements: String,
    #[serde(default)]
    pub sign: String,
    #[serde(default)]
    pub embed: Vec<String>,
    #[serde(default)]
    pub framework_version: String,
    /// A list file, relative to the tree, of what this component stages into
    /// its part of the sysroot beyond `exports.headers`: one file per line,
    /// each copied or run through unifdef first (`install.rs` has the format).
    #[serde(default)]
    pub install_list: String,
    /// Linker lists of the only symbols a dylib exports, one symbol or pattern
    /// per line, each passed as `-exported_symbols_list`; the linker takes them
    /// together.
    #[serde(default)]
    pub exported_symbols: Vec<String>,
    /// Linker lists of private symbols a dylib hides, in the same form, each
    /// passed as `-unexported_symbols_list` (Apple's unexports).
    #[serde(default)]
    pub unexported_symbols: Vec<String>,
    /// Linker lists of the symbols a dylib lays out first, in their order, each
    /// passed as `-order_file`.
    #[serde(default)]
    pub order_files: Vec<String>,
    /// Linker lists of second names for a dylib's symbols, `<symbol> <alias>`
    /// per line, each passed as `-alias_list`. ld64.lld has no such option, so
    /// Apple's ld64 links the component.
    #[serde(default)]
    pub alias_lists: Vec<String>,
    /// A hand-written text `.tbd` stub in the component directory that
    /// dependents link against (S03) before the dylib exists, for upward
    /// links (ADR-38, ADR-133).
    #[serde(default)]
    pub stub: String,
    /// Files a command writes before anything is compiled: a generated header
    /// or source that no built-in rule (mig, byacc) produces.
    #[serde(default)]
    pub generate: Vec<Generate>,
    /// Directories of the component's own sources that its compiles search
    /// for headers, in this order (an Xcode project's HEADER_SEARCH_PATHS).
    #[serde(default)]
    pub include_dirs: Vec<String>,
    /// The component is part of the system itself, so it also compiles
    /// against what its dependencies stage for the system's own use: ahead
    /// of each one's `usr/include`, its System.framework `PrivateHeaders` and
    /// its `usr/local/include`.
    #[serde(default)]
    pub private_headers: bool,
    /// Compile flags for some of the sources only (Xcode's per-file
    /// COMPILER_FLAGS), added after the target's `cflags`.
    #[serde(default)]
    pub file_flags: Vec<FileFlags>,
    /// Extra compilations of selected sources under different flags, one
    /// object set per variant (Libc's $NOCANCEL, $INODE64 and $1050 symbols).
    #[serde(default)]
    pub variant: Vec<Variant>,
    /// Flags for every mig run of the component's `.defs` sources (Xcode's
    /// OTHER_MIGFLAGS), before its include path.
    #[serde(default)]
    pub mig_flags: Vec<String>,
    /// The `.defs` sources whose server side is compiled too (Xcode's
    /// per-file ATTRIBUTES = (Client, Server)); every other one is compiled
    /// for its client side only, as Xcode's MIG rule does by default.
    #[serde(default)]
    pub mig_server: Vec<String>,
    #[serde(skip)]
    pub dir: PathBuf,
}

impl Manifest {
    /// Every source pattern of the component, whatever the target: its own
    /// `sources`, then each target's. For checks that look at all of them.
    pub fn all_sources(&self) -> impl Iterator<Item = &String> {
        self.sources
            .iter()
            .chain(self.flags.values().flat_map(|f| f.sources.iter()))
    }
}

/// `cflags`, and the `optimize` level if one is named, for the sources that
/// one of the `files` patterns matches.
#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct FileFlags {
    pub files: Vec<String>,
    #[serde(default)]
    pub cflags: Vec<String>,
    #[serde(default)]
    pub optimize: String,
}

/// One variant compilation: `files` patterns are compiled again with
/// `cflags` into their own object directory. `targets` limits the variant to
/// the named build targets (empty means all).
#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Variant {
    pub name: String,
    #[serde(alias = "sources")]
    pub files: Vec<String>,
    #[serde(default)]
    pub cflags: Vec<String>,
    #[serde(default)]
    pub targets: Vec<String>,
}

/// One generator step. `outputs` are written under the component's `gen/`
/// directory and `inputs` are read under its sources; an input written
/// `gen:<path>` is another step's output, which chains two steps. In `argv`, the words
/// `$in` and `$out` stand for those files, and `$src`, `$gen` and `$tree`
/// inside a word for the two directories and the tree root. A word
/// `$tree/<path>` is an input too, with everything below it if it is a
/// directory. `tool = "forge"` runs
/// forge itself with `argv` as its arguments (`forge syscalls`); without it
/// `argv[0]` is the program.
#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Generate {
    pub outputs: Vec<String>,
    #[serde(default)]
    pub inputs: Vec<String>,
    pub argv: Vec<String>,
    #[serde(default)]
    pub tool: String,
}

#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Deps {
    #[serde(default)]
    pub internal: Vec<String>,
    #[serde(default)]
    pub upward: Vec<String>,
    /// Components this one calls at run time through pointers they hand it,
    /// and does not link: libsystem_kernel gets dlsym from libdyld in
    /// `__libkernel_init` and loads no library (ADR-133). Neither a build-order
    /// edge nor a linker input; it only lets such a component link this one
    /// upward.
    #[serde(default)]
    pub runtime: Vec<String>,
    #[serde(default)]
    pub system: Vec<String>,
}

#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Exports {
    #[serde(default)]
    pub headers: Vec<String>,
    #[serde(default)]
    pub libs: Vec<String>,
    /// Second names of the library beside it, as `libobjc.dylib` for
    /// `libobjc.A.dylib`: symbolic links, which `-lobjc` finds.
    #[serde(default)]
    pub lib_links: Vec<String>,
}

// Schema-first: forge validates these tables today; forge build consumes the
// values in W1 (target compile/link flags, vendored provenance).
#[allow(dead_code)]
#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Flags {
    #[serde(default)]
    pub cflags: Vec<String>,
    #[serde(default)]
    pub ldflags: Vec<String>,
    /// Sources compiled for this target only, after the component's own
    /// `sources`: Apple builds a project's per-architecture folders (setjmp,
    /// atomics, string routines) for their architecture alone.
    #[serde(default)]
    pub sources: Vec<String>,
}

#[allow(dead_code)]
#[derive(Debug, Deserialize, Default, Clone)]
#[serde(deny_unknown_fields)]
pub struct Vendored {
    #[serde(default)]
    pub upstream: String,
    #[serde(default)]
    pub tag: String,
    #[serde(default)]
    pub license: String,
    #[serde(default)]
    pub patches: String,
    #[serde(default)]
    pub path: String,
}

pub fn load_all(tree: &Path) -> Result<BTreeMap<String, Manifest>, String> {
    let mut found = BTreeMap::new();
    let mut failures = Vec::new();
    collect(tree, tree, &mut found, &mut failures);
    if failures.is_empty() {
        resolve_member_lists(tree, &mut found)?;
        return Ok(found);
    }
    let lines: Vec<String> = failures.iter().map(|f| format!("error: {f}")).collect();
    Err(lines.join("\n"))
}

/// Resolves the `requiredlibs` and `optionallibs` member lists a vendored
/// component's source directory ships (the libSystem umbrella's, ADR-157): a
/// Rust port of Apple's xcodescripts/linker_arguments.sh. Each line names one
/// member dylib with `lib` and `.dylib` removed; a line may give alternatives
/// (`system_sim_kernel system_kernel`) and the first one a manifest in the
/// tree builds is used. A built member becomes a re-export and an internal
/// dependency of the component, so forge builds it first and passes it
/// `-reexport_library`. A line nothing builds yet is skipped; the
/// component's spec lists it as absent.
pub fn resolve_member_lists(
    tree: &Path,
    found: &mut BTreeMap<String, Manifest>,
) -> Result<(), String> {
    let mut providers: BTreeMap<String, String> = BTreeMap::new();
    for (name, m) in found.iter() {
        if m.kind != "dylib" {
            continue;
        }
        let mut libs = m.exports.libs.clone();
        if libs.is_empty() {
            libs.push(crate::ninja::dylib_name(m));
        }
        for lib in libs {
            let Some(short) = lib
                .strip_prefix("lib")
                .and_then(|s| s.strip_suffix(".dylib"))
            else {
                continue;
            };
            match providers.get(short) {
                Some(other) if other != name => {
                    return Err(format!(
                        "error: E-DUP-LIB: {other} and {name} both export lib{short}.dylib"
                    ));
                }
                Some(_) => {}
                None => {
                    providers.insert(short.to_string(), name.clone());
                }
            }
        }
    }
    let names: Vec<String> = found.keys().cloned().collect();
    for name in names {
        if found[&name].kind != "dylib" {
            continue;
        }
        let dir = tree.join(found[&name].source_dir());
        let mut resolved: Vec<String> = Vec::new();
        for list in ["requiredlibs", "optionallibs"] {
            let Ok(text) = std::fs::read_to_string(dir.join(list)) else {
                continue;
            };
            for line in text.lines() {
                let line = line.trim();
                if line.is_empty() || line.starts_with('#') {
                    continue;
                }
                let Some(provider) = line
                    .split_whitespace()
                    .find_map(|alt| providers.get(alt).cloned())
                else {
                    continue;
                };
                if !resolved.contains(&provider) {
                    resolved.push(provider);
                }
            }
        }
        let m = found.get_mut(&name).unwrap();
        for provider in resolved {
            if !m.deps.internal.contains(&provider) {
                m.deps.internal.push(provider.clone());
            }
            if !m.reexports.contains(&provider) {
                m.reexports.push(provider);
            }
        }
    }
    Ok(())
}

pub fn parse(text: &str) -> Result<Manifest, String> {
    let m: Manifest = toml::from_str(text).map_err(|e| schema_error(&e.to_string()))?;
    validate(&m)?;
    Ok(m)
}

fn schema_error(detail: &str) -> String {
    if detail.contains("unknown field") {
        format!("E-UNKNOWN-KEY: {detail}")
    } else {
        format!("E-SCHEMA: {detail}")
    }
}

fn is_safe_component(name: &str) -> bool {
    name != "."
        && name != ".."
        && !name.starts_with('.')
        && !name.contains('/')
        && !name.contains('\\')
        && !name.contains('\0')
}

/// A Mach-O dylib version as ld64 packs it into 32 bits: X.Y.Z in 16, 8 and
/// 8 bits, Y and Z optional.
fn is_dylib_version(v: &str) -> bool {
    let parts: Vec<&str> = v.split('.').collect();
    parts.len() <= 3
        && parts.iter().enumerate().all(|(i, p)| {
            let max = if i == 0 { 65535 } else { 255 };
            !p.is_empty()
                && p.bytes().all(|b| b.is_ascii_digit())
                && p.parse::<u32>().is_ok_and(|n| n <= max)
        })
}

pub fn validate(m: &Manifest) -> Result<(), String> {
    if m.name.is_empty() {
        return Err(String::from("E-SCHEMA: name must not be empty"));
    }
    if !is_safe_component(&m.name) {
        return Err(format!(
            "E-SCHEMA: name '{}' must be a single path component (no '/', '\\', '..' or leading '.')",
            m.name
        ));
    }
    if !crate::graph::is_layer(&m.layer) {
        return Err(format!(
            "E-SCHEMA: unknown layer '{}' (SYSTEM-DESIGN S01 layer table)",
            m.layer
        ));
    }
    if !KINDS.contains(&m.kind.as_str()) {
        return Err(format!(
            "E-SCHEMA: unknown kind '{}' (SYSTEM-DESIGN S01 kind list)",
            m.kind
        ));
    }
    if !STATES.contains(&m.state.as_str()) {
        return Err(format!(
            "E-SCHEMA: state '{}' must be one of: {}",
            m.state,
            STATES.join(", ")
        ));
    }
    // An unknown name in `targets` or `[flags.<target>]` is reported when a
    // command selects the component (S01), so it cannot stop the build of
    // another component.
    for t in &m.targets {
        if m.kind == "host-tool" && t != "host" {
            return Err(format!(
                "E-SCHEMA: component '{}' is a host-tool, which builds for target host only, not '{t}'",
                m.name
            ));
        }
    }
    if !m.deps.system.is_empty() && m.kind != "host-tool" {
        return Err(format!(
            "E-SCHEMA: component '{}' uses deps.system but kind is '{}'; system libraries are host-tool only",
            m.name, m.kind
        ));
    }
    if !m.recipe.is_empty() {
        if m.kind != "host-tool" && m.kind != crate::recipe::KIND {
            return Err(format!(
                "E-SCHEMA: component '{}' sets recipe but kind is '{}'; a recipe builds a host-tool or an upstream component",
                m.name, m.kind
            ));
        }
        if !m.sources.is_empty() || !m.cargo.is_empty() {
            return Err(format!(
                "E-SCHEMA: component '{}' sets recipe '{}'; the recipe builds it, so it lists no sources or cargo",
                m.name, m.recipe
            ));
        }
    }
    crate::recipe::check_schema(m)?;
    if !m.cargo.is_empty() && m.kind != "host-tool" {
        return Err(format!(
            "E-SCHEMA: component '{}' sets cargo but kind is '{}'; cargo builds a host-tool",
            m.name, m.kind
        ));
    }
    for (key, version) in [
        ("current_version", &m.current_version),
        ("compatibility_version", &m.compatibility_version),
    ] {
        if !version.is_empty() && !is_dylib_version(version) {
            return Err(format!(
                "E-SCHEMA: {key} '{version}' is not X[.Y[.Z]] (X up to 65535, Y and Z up to 255)"
            ));
        }
    }
    // ninja.rs writes a bundle's Info.plist and a framework's Versions/ from
    // these keys; on any other kind nothing would read them.
    let bundle = m.kind == "framework" || BUNDLE_KINDS.contains(&m.kind.as_str());
    if !m.bundle_id.is_empty() && !bundle {
        return Err(format!(
            "E-SCHEMA: component '{}' sets bundle_id, but kind '{}' is not a bundle",
            m.name, m.kind
        ));
    }
    if !m.framework_version.is_empty() && m.kind != "framework" {
        return Err(format!(
            "E-SCHEMA: component '{}' sets framework_version, but kind is '{}'",
            m.name, m.kind
        ));
    }
    if !SIGNS.contains(&m.sign.as_str()) && !m.sign.is_empty() {
        return Err(format!(
            "E-SCHEMA: sign '{}' must be 'adhoc' or 'none'",
            m.sign
        ));
    }
    check_rel(&m.source_root, "source_root")?;
    check_rel(&m.install_list, "install_list")?;
    for (key, lists) in [
        ("exported_symbols", &m.exported_symbols),
        ("unexported_symbols", &m.unexported_symbols),
        ("order_files", &m.order_files),
        ("alias_lists", &m.alias_lists),
    ] {
        for list in lists {
            if list.is_empty() {
                return Err(format!(
                    "E-SCHEMA: component '{}' has an empty {key} entry",
                    m.name
                ));
            }
            check_rel(list, key)?;
        }
    }
    check_rel(&m.stub, "stub")?;
    for dir in &m.include_dirs {
        if dir.is_empty() || dir.chars().any(char::is_control) {
            return Err(format!(
                "E-SCHEMA: component '{}' has an include_dirs entry that is empty or holds a control character",
                m.name
            ));
        }
        check_rel(dir, "an include_dirs entry")?;
    }
    check_optimize(&m.name, &m.optimize)?;
    for group in &m.file_flags {
        if group.files.is_empty() || (group.cflags.is_empty() && group.optimize.is_empty()) {
            return Err(format!(
                "E-SCHEMA: component '{}' has a file_flags entry without files or without cflags",
                m.name
            ));
        }
        check_optimize(&m.name, &group.optimize)?;
        no_level_flag(&m.name, "file_flags", &group.cflags)?;
        if let Some(word) = group
            .files
            .iter()
            .chain(&group.cflags)
            .find(|w| w.is_empty() || w.chars().any(char::is_control))
        {
            return Err(format!(
                "E-SCHEMA: file_flags word {word:?} is empty or holds a control character"
            ));
        }
    }
    let mut variant_names = BTreeMap::new();
    for (i, variant) in m.variant.iter().enumerate() {
        if variant.name.is_empty()
            || !variant
                .name
                .chars()
                .all(|c| c.is_ascii_alphanumeric() || matches!(c, '_' | '-' | '.'))
        {
            return Err(format!(
                "E-SCHEMA: component '{}' has a variant name {:?} that is not letters, digits, '_', '-' or '.'",
                m.name, variant.name
            ));
        }
        if variant_names.insert(&variant.name, i).is_some() {
            return Err(format!(
                "E-SCHEMA: component '{}' has two variants named '{}'",
                m.name, variant.name
            ));
        }
        if variant.files.is_empty() {
            return Err(format!(
                "E-SCHEMA: component '{}' variant '{}' names no files",
                m.name, variant.name
            ));
        }
        no_level_flag(&m.name, "a variant", &variant.cflags)?;
        if let Some(word) = variant
            .files
            .iter()
            .chain(&variant.cflags)
            .chain(&variant.targets)
            .find(|w| w.is_empty() || w.chars().any(char::is_control))
        {
            return Err(format!(
                "E-SCHEMA: component '{}' variant '{}' word {word:?} is empty or holds a control character",
                m.name, variant.name
            ));
        }
    }
    if let Some(word) = m
        .mig_flags
        .iter()
        .chain(&m.mig_server)
        .find(|w| w.is_empty() || w.chars().any(char::is_control))
    {
        return Err(format!(
            "E-SCHEMA: component '{}' has a mig_flags or mig_server word {word:?} that is empty or holds a control character",
            m.name
        ));
    }
    for g in &m.generate {
        if g.outputs.is_empty() {
            return Err(format!(
                "E-SCHEMA: component '{}' has a generate step that writes nothing",
                m.name
            ));
        }
        if g.argv.is_empty() && g.tool.is_empty() {
            return Err(format!(
                "E-SCHEMA: component '{}' has a generate step with no command",
                m.name
            ));
        }
        if !g.tool.is_empty() && g.tool != "forge" {
            return Err(format!(
                "E-SCHEMA: component '{}' has a generate step with tool '{}'; the one tool is forge",
                m.name, g.tool
            ));
        }
        for path in g.outputs.iter().chain(&g.inputs) {
            if path.is_empty() {
                return Err(format!(
                    "E-SCHEMA: component '{}' has a generate step with an empty path",
                    m.name
                ));
            }
            check_rel(path.strip_prefix("gen:").unwrap_or(path), "a generate path")?;
        }
        for chained in g.inputs.iter().filter_map(|i| i.strip_prefix("gen:")) {
            let written_elsewhere = m
                .generate
                .iter()
                .filter(|other| !std::ptr::eq(*other, g))
                .any(|other| other.outputs.iter().any(|o| o == chained));
            if !written_elsewhere {
                return Err(format!(
                    "E-SCHEMA: component '{}' has a generate step that reads gen:{chained}, which no other step writes",
                    m.name
                ));
            }
        }
        // The words are written into build.ninja, like the flags below.
        if let Some(word) = g
            .argv
            .iter()
            .chain(&g.outputs)
            .chain(&g.inputs)
            .find(|w| w.chars().any(char::is_control))
        {
            return Err(format!(
                "E-SCHEMA: generate word {word:?} holds a control character"
            ));
        }
    }
    check_rel(&m.vendored.patches, "vendored.patches")?;
    check_rel(&m.cargo, "cargo")?;
    check_rel(&m.recipe, "recipe")?;
    for input in &m.recipe_inputs {
        check_rel(input, "recipe_inputs")?;
    }
    // Flags are written into build.ninja, where a newline starts a statement.
    for (target, f) in &m.flags {
        // A target forge gives no level may still name its own.
        if crate::flags::target(target).is_some_and(|t| t.takes_optimize()) {
            no_level_flag(&m.name, &format!("flags.{target}"), &f.cflags)?;
        }
        if let Some(flag) = f
            .cflags
            .iter()
            .chain(&f.ldflags)
            .find(|flag| flag.chars().any(char::is_control))
        {
            return Err(format!(
                "E-SCHEMA: flag {flag:?} for {target} holds a control character"
            ));
        }
    }
    if !m.install_path.is_empty() && !Path::new(&m.install_path).is_absolute() {
        return Err(format!(
            "E-SCHEMA: install_path '{}' must be absolute",
            m.install_path
        ));
    }
    for r in &m.reexports {
        if !m.deps.internal.contains(r) {
            return Err(format!(
                "E-REEXPORT: component '{}' re-exports '{}' but does not depend on it",
                m.name, r
            ));
        }
    }
    Ok(())
}

fn check_rel(p: &str, what: &str) -> Result<(), String> {
    if p.is_empty() {
        return Ok(());
    }
    let path = Path::new(p);
    if path.is_absolute() {
        return Err(format!(
            "E-SCHEMA: {what} must be a relative path, got '{p}'"
        ));
    }
    if path.components().any(|c| c == Component::ParentDir) {
        return Err(format!("E-SCHEMA: {what} must not contain '..'"));
    }
    Ok(())
}

fn collect(
    root: &Path,
    dir: &Path,
    found: &mut BTreeMap<String, Manifest>,
    failures: &mut Vec<String>,
) {
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        // Discovery never follows a symbolic link: a link could point outside the
        // tree and pull a foreign manifest into the graph (BUG-27).
        let Ok(meta) = std::fs::symlink_metadata(&path) else {
            continue;
        };
        if meta.file_type().is_symlink() || !meta.is_dir() {
            continue;
        }
        let Some(name) = path.file_name().map(|n| n.to_string_lossy()) else {
            continue;
        };
        if name == "."
            || name == ".."
            || name.starts_with('.')
            || name == "build"
            || name == "target"
        {
            continue;
        }
        if dir == root.join("Tests") && name == "forge" {
            // Harness fixtures are separate forge roots driven with --root; their
            // manifests never join the main graph.
            continue;
        }
        let manifest_path = path.join("manifest.toml");
        if manifest_path.is_file() {
            let text = match std::fs::read_to_string(&manifest_path) {
                Ok(t) => t,
                Err(e) => {
                    failures.push(format!(
                        "E-IO: cannot read {}: {e}",
                        manifest_path.display()
                    ));
                    continue;
                }
            };
            match parse(&text) {
                Ok(mut m) => {
                    let dir = match path.strip_prefix(root) {
                        Ok(d) => d.to_path_buf(),
                        Err(e) => {
                            failures.push(format!("E-IO: {}: {e}", manifest_path.display()));
                            continue;
                        }
                    };
                    m.dir = dir;
                    // Only a build that links reads the stub, which is late to hear of it.
                    if !m.stub.is_empty() && !path.join(&m.stub).is_file() {
                        failures.push(format!(
                            "E-STUB-MISSING: component '{}' names the stub '{}', which is not in {}",
                            m.name,
                            m.stub,
                            m.dir.display()
                        ));
                    }
                    if let Some(prev) = found.get(&m.name) {
                        failures.push(format!(
                            "E-DUP-NAME: manifests {} and {} are both named '{}'",
                            prev.dir.display(),
                            m.dir.display(),
                            m.name
                        ));
                        continue;
                    }
                    found.insert(m.name.clone(), m);
                }
                Err(e) => {
                    failures.push(format!(
                        "E-SCHEMA: bad manifest {}: {e}",
                        manifest_path.display()
                    ));
                }
            }
        }
        collect(root, &path, found, failures);
    }
}

/// `optimize` is empty or a level of the table (ADR-760).
fn check_optimize(component: &str, level: &str) -> Result<(), String> {
    if level.is_empty() || crate::flags::optimize_flag(level).is_some() {
        return Ok(());
    }
    let known: Vec<&str> = crate::flags::optimize_levels()
        .map(|(name, _)| name)
        .collect();
    Err(format!(
        "E-SCHEMA: component '{component}' has optimize = {level:?}; the levels are {}",
        known.join(", ")
    ))
}

/// The level has one place, `optimize`: a `-O` flag beside it would leave the
/// reader to work out which of the two counts (ADR-760).
fn no_level_flag(component: &str, place: &str, cflags: &[String]) -> Result<(), String> {
    match cflags.iter().find(|f| crate::flags::is_optimize_flag(f)) {
        Some(flag) => Err(format!(
            "E-SCHEMA: component '{component}' has {flag} in the cflags of {place}; the level is set with optimize (size, speed or fastest)"
        )),
        None => Ok(()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const GOOD: &str = r#"
name = "libdispatch"
layer = "foundation"
license = "Apache-2.0"
state = "working"
kind = "dylib"
sources = ["src/**.c", "src/**.s"]
source_root = ""
install_name = "/usr/lib/system/libdispatch.dylib"
install_path = "/usr/lib/system"
current_version = "1.0.0"
compatibility_version = "1.0.0"
reexports = []
umbrella = "System"
targets = ["x86_64-graphyx", "arm64-graphyx"]
cargo = ""

[exports]
headers = ["dispatch/**.h", "os/**.h"]
libs = ["libdispatch.dylib"]

[deps]
internal = ["libsystem_kernel"]
upward = []
system = []

[flags.x86_64-graphyx]
cflags = ["-fno-common"]
ldflags = []

[vendored]
upstream = "https://github.com/apple-oss-distributions/libdispatch"
tag = "libdispatch-1.0"
license = "Apache-2.0"
patches = "Foundation/libdispatch/patches"
"#;

    #[test]
    fn install_list_and_generate_parse_and_are_checked() {
        let base = GOOD.replace(
            "cargo = \"\"\n",
            "install_list = \"Manifests/x/list.txt\"\n",
        );
        let step = "\n[[generate]]\noutputs = [\"sys/g.h\"]\ninputs = [\"make.sh\"]\nargv = [\"sh\", \"$in\", \"$out\"]\n";
        let m = parse(&format!("{base}{step}")).expect("parses");
        assert_eq!(m.install_list, "Manifests/x/list.txt");
        assert_eq!(m.generate[0].outputs, vec!["sys/g.h"]);
        assert_eq!(m.generate[0].argv, vec!["sh", "$in", "$out"]);
        for (bad, why) in [
            (step.replace("[\"sys/g.h\"]", "[]"), "writes nothing"),
            (
                step.replace("[\"sh\", \"$in\", \"$out\"]", "[]"),
                "no command",
            ),
            (step.replace("sys/g.h", "../g.h"), "must not contain '..'"),
            (step.replace("make.sh", "/bin/make.sh"), "relative path"),
            (
                step.replace("argv =", "tool = \"gentool\"\nargv ="),
                "the one tool is forge",
            ),
        ] {
            let err = parse(&format!("{base}{bad}")).unwrap_err();
            assert!(err.contains("E-SCHEMA") && err.contains(why), "{err}");
        }
        let err =
            parse(&GOOD.replace("cargo = \"\"\n", "install_list = \"../list.txt\"\n")).unwrap_err();
        assert!(err.contains("install_list must not contain '..'"), "{err}");
        // The keys of a system library: checked like every other path and flag.
        let system = "include_dirs = [\"mach\"]\nprivate_headers = true\n";
        let flagged = "\n[[file_flags]]\nfiles = [\"src/a.c\"]\ncflags = [\"-fno-builtin\"]\n";
        let m = parse(&format!(
            "{}{flagged}",
            GOOD.replace("cargo = \"\"\n", system)
        ))
        .expect("parses");
        assert_eq!(m.include_dirs, vec!["mach"]);
        assert!(m.private_headers);
        assert_eq!(m.file_flags[0].cflags, vec!["-fno-builtin"]);
        for (bad, why) in [
            (
                system.replace("\"mach\"", "\"../mach\"") + flagged,
                "must not contain '..'",
            ),
            (
                system.replace("\"mach\"", "\"\"") + flagged,
                "include_dirs entry that is empty",
            ),
            (
                system.to_string() + &flagged.replace("[\"src/a.c\"]", "[]"),
                "without files or without cflags",
            ),
            (
                system.to_string() + &flagged.replace("[\"-fno-builtin\"]", "[]"),
                "without files or without cflags",
            ),
            (
                system.to_string() + &flagged.replace("-fno-builtin", ""),
                "is empty or holds a control character",
            ),
        ] {
            let (keys, table) = bad
                .split_once("\n[[")
                .map(|(k, t)| (k.to_string() + "\n", format!("\n[[{t}")))
                .unwrap();
            let err =
                parse(&format!("{}{table}", GOOD.replace("cargo = \"\"\n", &keys))).unwrap_err();
            assert!(
                err.contains("E-SCHEMA") && err.contains(why),
                "{why}: {err}"
            );
        }
        // A step may read what another step wrote, and only that.
        let chain = "\n[[generate]]\noutputs = [\"g.h\"]\ninputs = [\"gen:sys/g.h\"]\nargv = [\"cp\", \"$in\", \"$out\"]\n";
        let m = parse(&format!("{base}{step}{chain}")).expect("a chained step parses");
        assert_eq!(m.generate[1].inputs, vec!["gen:sys/g.h"]);
        for bad in [
            chain.replace("gen:sys/g.h", "gen:g.h"),
            chain.replace("sys/g.h", "none.h"),
        ] {
            let err = parse(&format!("{base}{step}{bad}")).unwrap_err();
            assert!(err.contains("which no other step writes"), "{err}");
        }
    }

    #[test]
    fn full_contract_manifest_parses() {
        let m = parse(GOOD).expect("contract manifest must parse");
        assert_eq!(m.name, "libdispatch");
        assert_eq!(m.kind, "dylib");
        assert_eq!(m.state, "working");
        assert_eq!(m.install_name, "/usr/lib/system/libdispatch.dylib");
        assert_eq!(m.current_version, "1.0.0");
        assert_eq!(m.exports.libs, vec!["libdispatch.dylib"]);
        assert_eq!(m.deps.internal, vec!["libsystem_kernel"]);
        assert_eq!(
            m.flags["x86_64-graphyx"].cflags,
            vec!["-fno-common".to_string()]
        );
        assert_eq!(m.vendored.tag, "libdispatch-1.0");
    }

    #[test]
    fn bundle_keys_parse() {
        let text = r#"
name = "Kit"
layer = "frameworks"
license = "BSD-2-Clause"
state = "incomplete"
kind = "framework"
sources = []
info_plist = "Info.plist"
bundle_id = "org.graphyx.Kit"
resources = ["Resources/**"]
entitlements = "Kit.entitlements"
sign = "adhoc"
embed = ["KitHelper"]
framework_version = "C"
"#;
        let m = parse(text).expect("bundle manifest must parse");
        assert_eq!(m.bundle_id, "org.graphyx.Kit");
        assert_eq!(m.framework_version, "C");
        assert_eq!(m.embed, vec!["KitHelper"]);
    }

    #[test]
    fn minimal_manifest_parses() {
        let text = r#"
name = "tiny"
layer = "foundation"
license = "MIT"
state = "experimental"
kind = "data"
sources = []
"#;
        parse(text).expect("minimal manifest must parse");
    }

    #[test]
    fn unknown_top_level_key_is_rejected() {
        let text = GOOD.replace(
            "umbrella = \"System\"",
            "umbrella = \"System\"\nfrobnicate = 1",
        );
        let err = parse(&text).unwrap_err();
        assert!(err.starts_with("E-UNKNOWN-KEY"), "got: {err}");
        assert!(err.contains("frobnicate"), "got: {err}");
    }

    #[test]
    fn unknown_nested_key_is_rejected() {
        let text = GOOD.replace("[deps]\n", "[deps]\nexternal = []\n");
        let err = parse(&text).unwrap_err();
        assert!(err.starts_with("E-UNKNOWN-KEY"), "got: {err}");
    }

    #[test]
    fn unknown_export_and_flag_keys_are_rejected() {
        let text = GOOD.replace("[exports]\n", "[exports]\nmodules = []\n");
        assert!(parse(&text).unwrap_err().starts_with("E-UNKNOWN-KEY"));
        let text = GOOD.replace("[vendored]\n", "[vendored]\nbranch = \"main\"\n");
        assert!(parse(&text).unwrap_err().starts_with("E-UNKNOWN-KEY"));
        let text = GOOD.replace(
            "[flags.x86_64-graphyx]\n",
            "[flags.x86_64-graphyx]\nasflags = []\n",
        );
        assert!(parse(&text).unwrap_err().starts_with("E-UNKNOWN-KEY"));
    }

    #[test]
    fn name_with_a_separator_is_rejected() {
        let text = GOOD.replace("name = \"libdispatch\"", "name = \"../../x\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("single path component"), "got: {err}");
    }

    #[test]
    fn name_that_is_a_parent_is_rejected() {
        let text = GOOD.replace("name = \"libdispatch\"", "name = \"..\"");
        assert!(parse(&text).unwrap_err().contains("single path component"));
    }

    #[test]
    fn name_with_a_leading_dot_is_rejected() {
        let text = GOOD.replace("name = \"libdispatch\"", "name = \".hidden\"");
        assert!(parse(&text).unwrap_err().contains("single path component"));
    }

    #[test]
    fn unknown_kind_is_rejected() {
        let text = GOOD.replace("kind = \"dylib\"", "kind = \"widget\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("unknown kind 'widget'"), "got: {err}");
    }

    #[test]
    fn unknown_layer_is_rejected() {
        let text = GOOD.replace("layer = \"foundation\"", "layer = \"middleware\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("unknown layer 'middleware'"), "got: {err}");
    }

    #[test]
    fn unknown_state_is_rejected() {
        let text = GOOD.replace("state = \"working\"", "state = \"wip\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("state 'wip'"), "got: {err}");
    }

    /// S01: like `targets`, a `[flags.<target>]` table is checked when a
    /// command selects the component, not while the tree is read.
    #[test]
    fn unknown_target_in_flags_parses() {
        let text = GOOD.replace("[flags.x86_64-graphyx]", "[flags.mips-graphyx]");
        let m = parse(&text).expect("checked at selection");
        assert!(m.flags.contains_key("mips-graphyx"));
    }

    #[test]
    fn system_deps_are_host_tool_only() {
        let text = GOOD.replace("system = []", "system = [\"libz\"]");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("deps.system"), "got: {err}");
        let ok = GOOD
            .replace("kind = \"dylib\"", "kind = \"host-tool\"")
            .replace("system = []", "system = [\"libz\"]")
            .replace(
                "targets = [\"x86_64-graphyx\", \"arm64-graphyx\"]",
                "targets = [\"host\"]",
            );
        parse(&ok).expect("host-tool may use deps.system");
    }

    /// S01: host tools build for target `host`; a Darwin target in their
    /// list would be silently ignored, so it is refused.
    #[test]
    fn a_host_tool_builds_for_host_only() {
        let text = GOOD.replace("kind = \"dylib\"", "kind = \"host-tool\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("builds for target host only"), "{err}");
        let m =
            parse(&text.replace("targets = [\"x86_64-graphyx\", \"arm64-graphyx\"]", "")).unwrap();
        assert!(m.supports("host") && !m.supports("x86_64-graphyx"));
    }

    /// ADR-36: a recipe builds a stage-1 host tool on its own, so the
    /// component cannot also hand forge sources or a crate.
    #[test]
    fn a_recipe_builds_a_host_tool_alone() {
        let tool = |extra: &str| {
            format!(
                "name = \"llvm\"\nlayer = \"build-toolchain\"\nlicense = \"Apache-2.0 WITH LLVM-exception\"\n\
                 state = \"working\"\nkind = \"host-tool\"\nsources = []\n\
                 recipe = \"Tools/toolchain/stage1.sh\"\n{extra}"
            )
        };
        let m = parse(&tool("")).expect("a recipe host-tool parses");
        assert_eq!(m.recipe, "Tools/toolchain/stage1.sh");
        assert!(m.supports("host") && !m.supports("x86_64-graphyx"));
        let err = parse(&tool("cargo = \"Cargo.toml\"\n")).unwrap_err();
        assert!(err.contains("lists no sources or cargo"), "{err}");
        let err = parse(&tool("").replace("sources = []", "sources = [\"a.c\"]")).unwrap_err();
        assert!(err.contains("lists no sources"), "{err}");
        let err = parse(&tool("").replace("host-tool", "executable")).unwrap_err();
        assert!(err.contains("a recipe builds a host-tool"), "{err}");
        for bad in ["/etc/stage1.sh", "../stage1.sh"] {
            let err = parse(&tool("").replace("Tools/toolchain/stage1.sh", bad)).unwrap_err();
            assert!(err.contains("E-SCHEMA: recipe"), "{bad}: {err}");
        }
    }

    /// ADR-72: the build hook contract is gone, so `hook` is a key forge does
    /// not know, with or without a value, like any other.
    #[test]
    fn a_hook_key_is_refused_as_unknown() {
        for hook in ["hook = \"\"", "hook = \"Tools/gen-syscall-tables\""] {
            let text = GOOD.replace("cargo = \"\"", hook);
            let err = parse(&text).unwrap_err();
            assert!(err.starts_with("E-UNKNOWN-KEY"), "{hook}: {err}");
            assert!(err.contains("`hook`"), "{hook}: {err}");
        }
    }

    #[test]
    fn sign_is_adhoc_or_none() {
        let text = GOOD.replace("umbrella = \"System\"", "sign = \"hardened\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("sign 'hardened'"), "got: {err}");
    }

    #[test]
    fn source_root_must_stay_inside_the_tree() {
        let text = GOOD.replace("source_root = \"\"", "source_root = \"/etc\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("source_root"), "got: {err}");
        let text = GOOD.replace("source_root = \"\"", "source_root = \"../escape\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("source_root"), "got: {err}");
        let text = GOOD.replace(
            "source_root = \"\"",
            "source_root = \"Kernel/xnu/libsyscall\"",
        );
        parse(&text).expect("external tree-relative source_root is accepted");
    }

    /// The cargo manifest is read from the component directory; it may not
    /// name a file elsewhere.
    #[test]
    fn cargo_must_stay_inside_the_component() {
        for cargo in ["../../../outside/Cargo.toml", "/etc/Cargo.toml"] {
            let text = format!("{BASE}cargo = \"{cargo}\"\n").replace("dylib", "host-tool");
            let err = parse(&text).unwrap_err();
            assert!(err.contains("E-SCHEMA: cargo"), "{cargo}: {err}");
        }
    }

    /// A flag becomes text in build.ninja, where a newline would start a
    /// new statement.
    #[test]
    fn a_flag_with_a_control_character_is_refused() {
        for (key, flag) in [("cflags", "-g\\nbuild evil: phony"), ("ldflags", "-x\\r")] {
            let text = format!("{BASE}[flags.x86_64-graphyx]\n{key} = [\"{flag}\"]\n");
            let err = parse(&text).unwrap_err();
            assert!(
                err.contains("E-SCHEMA") && err.contains("control character"),
                "{err}"
            );
        }
    }

    /// ADR-760: the level is `optimize`, with the names of the table.
    #[test]
    fn optimize_names_a_level_of_the_table() {
        let m = parse(BASE).unwrap();
        assert_eq!(m.optimize, "");
        for level in ["size", "speed", "fastest"] {
            let m = parse(&format!("optimize = \"{level}\"\n{BASE}")).unwrap();
            assert_eq!(m.optimize, level);
        }
        for bad in ["2", "-O2", "Speed", "fast"] {
            let err = parse(&format!("optimize = \"{bad}\"\n{BASE}")).unwrap_err();
            assert!(
                err.contains("E-SCHEMA") && err.contains("the levels are size, speed, fastest"),
                "{bad}: {err}"
            );
        }
    }

    /// A `-O` flag beside `optimize` would be a second answer to one question.
    #[test]
    fn a_level_among_the_flags_is_refused() {
        for flag in ["-Os", "-O2", "-O3", "-O0", "-Oz", "-Ofast", "-O"] {
            for table in [
                format!("[flags.x86_64-graphyx]\ncflags = [\"{flag}\"]\n"),
                format!("[flags.arm64-graphyx]\ncflags = [\"-g\", \"{flag}\"]\n"),
                format!("[[file_flags]]\nfiles = [\"a.c\"]\ncflags = [\"{flag}\"]\n"),
                format!("[[variant]]\nname = \"v\"\nfiles = [\"a.c\"]\ncflags = [\"{flag}\"]\n"),
            ] {
                let err = parse(&format!("{BASE}{table}")).unwrap_err();
                assert!(
                    err.contains("E-SCHEMA") && err.contains("the level is set with optimize"),
                    "{table}: {err}"
                );
            }
        }
        // forge gives the loader and host tools no level, so they keep theirs.
        for target in ["x86_64-uefi", "host", "riscv64-testkernel"] {
            parse(&format!("{BASE}[flags.{target}]\ncflags = [\"-O2\"]\n"))
                .unwrap_or_else(|e| panic!("{target}: {e}"));
        }
    }

    /// A file may have a level of its own, with or without other flags.
    #[test]
    fn file_flags_may_name_a_level_alone() {
        let m = parse(&format!(
            "{BASE}[[file_flags]]\nfiles = [\"a.c\"]\noptimize = \"fastest\"\n"
        ))
        .unwrap();
        assert_eq!(m.file_flags[0].optimize, "fastest");
        assert!(m.file_flags[0].cflags.is_empty());
        let err = parse(&format!(
            "{BASE}[[file_flags]]\nfiles = [\"a.c\"]\noptimize = \"3\"\n"
        ))
        .unwrap_err();
        assert!(err.contains("the levels are"), "{err}");
    }

    #[test]
    fn empty_name_is_rejected() {
        let text = GOOD.replace("name = \"libdispatch\"", "name = \"\"");
        let err = parse(&text).unwrap_err();
        assert!(err.contains("name must not be empty"), "got: {err}");
    }

    #[test]
    fn missing_required_key_is_a_schema_error() {
        let text = GOOD.replace("state = \"working\"", "");
        let err = parse(&text).unwrap_err();
        assert!(err.starts_with("E-SCHEMA"), "got: {err}");
    }

    #[test]
    fn every_kind_is_accepted_for_a_minimal_manifest() {
        for kind in KINDS {
            // Minimal for this kind is a recipe, what it installs and for which target.
            let more = if *kind == crate::recipe::KIND {
                "recipe = \"k.sh\"\nlibraries = [\"usr/lib/k.dylib\"]\ntargets = [\"arm64-graphyx\"]\n"
            } else {
                ""
            };
            let text = format!(
                "name = \"k\"\nlayer = \"foundation\"\nlicense = \"MIT\"\nstate = \"experimental\"\nkind = \"{kind}\"\nsources = []\n{more}"
            );
            parse(&text).unwrap_or_else(|e| panic!("kind {kind} must be valid: {e}"));
        }
    }

    #[test]
    fn every_target_is_accepted() {
        for t in crate::flags::TARGETS.iter().map(|t| t.name) {
            let text = format!(
                "name = \"t\"\nlayer = \"foundation\"\nlicense = \"MIT\"\nstate = \"experimental\"\nkind = \"data\"\nsources = []\ntargets = [\"{t}\"]\n"
            );
            parse(&text).unwrap_or_else(|e| panic!("target {t} must be valid: {e}"));
        }
    }

    const BASE: &str = "name = \"libcore\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\nkind = \"dylib\"\nsources = []\n";

    #[test]
    fn install_path_must_be_absolute() {
        let err = parse(&format!("{BASE}install_path = \"usr/lib\"\n")).unwrap_err();
        assert!(err.contains("install_path"), "{err}");
        assert!(parse(&format!("{BASE}install_path = \"/usr/lib\"\n")).is_ok());
    }

    #[test]
    fn cargo_builds_only_a_host_tool() {
        let err = parse(&format!("{BASE}cargo = \"Cargo.toml\"\n")).unwrap_err();
        assert!(
            err.contains("E-SCHEMA") && err.contains("sets cargo"),
            "{err}"
        );
    }

    #[test]
    fn dylib_versions_are_what_ld64_packs() {
        for good in ["1", "1.2", "1.2.3", "65535.255.255"] {
            let text = format!("{BASE}current_version = \"{good}\"\n");
            parse(&text).unwrap_or_else(|e| panic!("{good}: {e}"));
        }
        for bad in ["abc", "1.2.3.4", "1..2", "65536", "1.256", "-1", "1.2a"] {
            let text = format!("{BASE}compatibility_version = \"{bad}\"\n");
            let err = parse(&text).unwrap_err();
            assert!(err.contains("compatibility_version"), "{bad}: {err}");
        }
    }

    #[test]
    fn bundle_keys_need_a_bundle_kind() {
        let err = parse(&format!("{BASE}bundle_id = \"org.graphyx.core\"\n")).unwrap_err();
        assert!(
            err.contains("E-SCHEMA") && err.contains("bundle_id"),
            "{err}"
        );
        let err = parse(&format!("{BASE}framework_version = \"B\"\n")).unwrap_err();
        assert!(
            err.contains("E-SCHEMA") && err.contains("framework_version"),
            "{err}"
        );
        let app = BASE.replace("\"dylib\"", "\"app\"");
        assert!(parse(&format!("{app}bundle_id = \"org.graphyx.core\"\n")).is_ok());
        let err = parse(&format!("{app}framework_version = \"B\"\n")).unwrap_err();
        assert!(err.contains("framework_version"), "{err}");
    }

    #[test]
    fn member_lists_become_reexports_of_built_members_only() {
        let root = std::env::temp_dir().join(format!("forge-members-{}", std::process::id()));
        let sys = root.join("Libraries/libSystem");
        std::fs::create_dir_all(&sys).unwrap();
        std::fs::write(
            sys.join("requiredlibs"),
            "system_sim_kernel system_kernel\nsystem_c\nnot_built\n",
        )
        .unwrap();
        std::fs::write(sys.join("optionallibs"), "# optional\nsystem_c\nlazy\n").unwrap();
        let mk = |name: &str, lib: &str, source_root: &str| {
            let text = format!(
                "name = \"{name}\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = []\n\
                 source_root = \"{source_root}\"\n[exports]\nlibs = [\"{lib}\"]\n"
            );
            parse(&text).unwrap()
        };
        let mut found = BTreeMap::new();
        found.insert(
            "libSystem".to_string(),
            mk("libSystem", "libSystem.B.dylib", "Libraries/libSystem"),
        );
        found.insert(
            "libsyscall".to_string(),
            mk("libsyscall", "libsystem_kernel.dylib", "K"),
        );
        found.insert("Libc".to_string(), mk("Libc", "libsystem_c.dylib", "L"));
        resolve_member_lists(&root, &mut found).unwrap();
        let m = &found["libSystem"];
        assert_eq!(m.reexports, vec!["libsyscall", "Libc"]);
        assert_eq!(m.deps.internal, vec!["libsyscall", "Libc"]);
    }

    #[test]
    fn two_components_exporting_one_lib_is_an_error() {
        let root = std::env::temp_dir().join(format!("forge-duplib-{}", std::process::id()));
        let mk = |name: &str| {
            parse(&format!(
                "name = \"{name}\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = []\n\
                 [exports]\nlibs = [\"libdup.dylib\"]\n"
            ))
            .unwrap()
        };
        let mut found = BTreeMap::new();
        found.insert("one".to_string(), mk("one"));
        found.insert("two".to_string(), mk("two"));
        let err = resolve_member_lists(&root, &mut found).unwrap_err();
        assert!(err.contains("E-DUP-LIB"), "{err}");
    }

    #[test]
    fn a_reexport_must_be_a_dependency() {
        let err = parse(&format!("{BASE}reexports = [\"libkernel\"]\n")).unwrap_err();
        assert!(err.contains("E-REEXPORT"), "{err}");
        let ok = format!("{BASE}reexports = [\"libkernel\"]\n[deps]\ninternal = [\"libkernel\"]\n");
        assert!(parse(&ok).is_ok());
    }
}
