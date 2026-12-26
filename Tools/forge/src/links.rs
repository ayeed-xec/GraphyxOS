// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge check-links`: every undefined symbol of a built dylib must be exported
//! by one of its declared link dependencies, or listed as an explicit known
//! gap in `Manifests/known-gaps.toml` (ADR-110). The link itself allows only
//! the listed gap symbols to stay undefined (`-U` per symbol, ADR-111), so an
//! unlisted symbol fails the link and a gap whose symbol stops being
//! undefined fails here as stale so the list stays exact.

use crate::manifest::Manifest;
use serde::Deserialize;
use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;
use std::process::Command;

const KNOWN_GAPS_PATH: &str = "Manifests/known-gaps.toml";

#[derive(Debug, Deserialize, Default)]
#[serde(deny_unknown_fields)]
pub(crate) struct GapFile {
    #[serde(default)]
    gap: Vec<GapEntry>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
struct GapEntry {
    component: String,
    target: String,
    provider: String,
    symbols: Vec<String>,
}

impl GapFile {
    fn parse(text: &str, origin: &str) -> Result<Self, String> {
        let file: GapFile =
            toml::from_str(text).map_err(|e| format!("error: E-GAPS: {origin}: {e}"))?;
        let mut listed: BTreeSet<(String, String, String)> = BTreeSet::new();
        for entry in &file.gap {
            for (field, value) in [
                ("component", &entry.component),
                ("target", &entry.target),
                ("provider", &entry.provider),
            ] {
                if value.trim().is_empty() {
                    return Err(format!(
                        "error: E-GAPS: {origin}: a gap entry has an empty {field}"
                    ));
                }
            }
            if entry.symbols.is_empty() {
                return Err(format!(
                    "error: E-GAPS: {origin}: {} ({}) provider {} lists no symbols",
                    entry.component, entry.target, entry.provider
                ));
            }
            for symbol in &entry.symbols {
                if symbol.trim().is_empty() {
                    return Err(format!(
                        "error: E-GAPS: {origin}: {} ({}) provider {} has an empty symbol",
                        entry.component, entry.target, entry.provider
                    ));
                }
                let key = (
                    entry.component.clone(),
                    entry.target.clone(),
                    symbol.clone(),
                );
                if !listed.insert(key) {
                    return Err(format!(
                        "error: E-GAPS: {origin}: {symbol} is listed twice for {} ({})",
                        entry.component, entry.target
                    ));
                }
            }
        }
        Ok(file)
    }

    /// Provider -> symbols for one component and target.
    fn expected(&self, component: &str, target: &str) -> BTreeMap<String, BTreeSet<String>> {
        let mut expected: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
        for entry in &self.gap {
            if entry.component == component && entry.target == target {
                expected
                    .entry(entry.provider.clone())
                    .or_default()
                    .extend(entry.symbols.iter().cloned());
            }
        }
        expected
    }

    /// Every symbol listed as a known gap for one component and target,
    /// sorted: the linker may leave only these undefined (`-U` per symbol).
    pub(crate) fn link_allowance(&self, component: &str, target: &str) -> Vec<String> {
        self.expected(component, target)
            .into_values()
            .flatten()
            .collect::<BTreeSet<String>>()
            .into_iter()
            .collect()
    }
}

pub(crate) fn load_gaps(tree: &Path) -> Result<GapFile, String> {
    let path = tree.join(KNOWN_GAPS_PATH);
    match std::fs::read_to_string(&path) {
        Ok(text) => GapFile::parse(&text, KNOWN_GAPS_PATH),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(GapFile::default()),
        Err(e) => Err(format!("error: cannot read {KNOWN_GAPS_PATH}: {e}")),
    }
}

/// A checked component may not ask the linker for blanket dynamic lookup:
/// only the listed known-gap symbols may stay undefined (ADR-111).
fn dynamic_lookup_refused(component: &str, target: &str, m: &Manifest) -> Result<(), String> {
    let flags = m
        .flags
        .get(target)
        .map(|f| f.ldflags.as_slice())
        .unwrap_or(&[]);
    if flags.iter().any(|f| f.contains("dynamic_lookup")) {
        return Err(format!(
            "error: E-DYNAMIC-LOOKUP {component} ({target}): remove -undefined dynamic_lookup; declare the link dependency or list each missing symbol in {KNOWN_GAPS_PATH}"
        ));
    }
    Ok(())
}

#[allow(clippy::too_many_arguments)]
fn judge(
    component: &str,
    target: &str,
    lib: &str,
    deps: &[String],
    imports: &BTreeSet<String>,
    exported: &BTreeSet<String>,
    gaps: &GapFile,
) -> Result<String, String> {
    let remaining: BTreeSet<String> = imports.difference(exported).cloned().collect();
    let expected = gaps.expected(component, target);
    let listed: BTreeSet<String> = expected
        .values()
        .flat_map(|symbols| symbols.iter().cloned())
        .collect();
    let unlisted: Vec<&String> = remaining.difference(&listed).collect();
    let stale: Vec<&String> = listed.difference(&remaining).collect();
    if !unlisted.is_empty() || !stale.is_empty() {
        let mut lines = Vec::new();
        for symbol in unlisted {
            lines.push(format!(
                "error: E-LINKSUBSET: {lib} ({target}) imports {symbol}, not exported by any declared link dependency [{}] or listed in {KNOWN_GAPS_PATH}",
                deps.join(", ")
            ));
        }
        for symbol in stale {
            let provider = expected
                .iter()
                .find(|(_, symbols)| symbols.iter().any(|s| s == symbol))
                .map(|(provider, _)| provider.as_str())
                .unwrap_or("?");
            lines.push(format!(
                "error: E-GAP-STALE: {lib} ({target}) lists {symbol} (provider {provider}) in {KNOWN_GAPS_PATH}, but it is no longer undefined; remove it from the list"
            ));
        }
        return Err(lines.join("\n"));
    }
    if listed.is_empty() {
        return Ok(format!(
            "link subset ok: {lib} ({target}): {} undefined, all exported by [{}]",
            imports.len(),
            deps.join(", ")
        ));
    }
    let counts: Vec<String> = expected
        .iter()
        .filter(|(_, symbols)| !symbols.is_empty())
        .map(|(provider, symbols)| format!("{provider}: {}", symbols.len()))
        .collect();
    Ok(format!(
        "link subset ok: {lib} ({target}): {} undefined, {} known gaps [{}], rest exported by [{}]",
        imports.len(),
        listed.len(),
        counts.join(", "),
        deps.join(", ")
    ))
}

/// The staged library of a link dependency, at the path the build staged it
/// to (normally `sysroot/<dep>/usr/lib/<file>`, `/usr/lib/system` for a
/// manifest with that `install_path`).
fn dep_lib_path(build: &Path, dm: &Manifest) -> std::path::PathBuf {
    build.join(crate::ninja::staged_lib(dm))
}

/// The file that says what a link dependency exports: the library itself, or
/// its stub when the build needed no more of it, as with an upward dependency
/// (ADR-184). The stub is held to the library where that one is checked.
fn dep_exports_path(build: &Path, dm: &Manifest) -> Option<std::path::PathBuf> {
    let stub = crate::ninja::stub_output(dm).map(|s| build.join(s));
    std::iter::once(dep_lib_path(build, dm))
        .chain(stub)
        .find(|p| p.is_file())
}

/// Every name a stub promises must be one the library exports.
fn stub_holds(
    component: &str,
    target: &str,
    stub: &str,
    promised: &BTreeSet<String>,
    exported: &BTreeSet<String>,
) -> Result<(), String> {
    let missing: Vec<&str> = promised.difference(exported).map(String::as_str).collect();
    if missing.is_empty() {
        return Ok(());
    }
    Err(format!(
        "error: E-STUB-STALE: {component} ({target}): {stub} lists names the library does not export: {}",
        missing.join(", ")
    ))
}

pub fn check(
    tree: &Path,
    manifests: &BTreeMap<String, Manifest>,
    target: &str,
    names: &[String],
) -> Result<(), String> {
    let build = super::build_root(tree).join(target);
    let selected: Vec<String> = if names.is_empty() {
        manifests
            .values()
            .filter(|m| m.kind == "dylib" && m.install_name.starts_with("/usr/lib/system/"))
            .map(|m| m.name.clone())
            .collect()
    } else {
        names.to_vec()
    };
    if selected.is_empty() {
        return Ok(());
    }
    let gaps = load_gaps(tree)?;
    let mut checked = 0;
    let mut messages = Vec::new();
    for name in &selected {
        let m = manifests
            .get(name)
            .ok_or_else(|| format!("error: no component named '{name}'"))?;
        if m.kind != "dylib" {
            continue;
        }
        let lib = crate::ninja::dylib_name(m);
        let path = build.join(&m.name).join(&lib);
        if !path.is_file() {
            return Err(format!(
                "error: E-NOT-BUILT {name}: {} is not built; run `forge build -t {target} {name}` first",
                path.display()
            ));
        }
        dynamic_lookup_refused(&m.name, target, m)?;
        if let Some(stub) = crate::ninja::stub_output(m).map(|s| build.join(s)) {
            if stub.is_file() {
                stub_holds(
                    name,
                    target,
                    &m.stub,
                    &nm(&stub, &["-gUj"])?,
                    &nm(&path, &["-gUj"])?,
                )?;
            }
        }
        let imports = nm(&path, &["-u"])?;
        let mut deps = Vec::new();
        let mut exported = BTreeSet::new();
        for dep in m.deps.internal.iter().chain(m.deps.upward.iter()) {
            let Some(dm) = manifests.get(dep) else {
                continue;
            };
            if dm.kind != "dylib" {
                continue;
            }
            let Some(dep_path) = dep_exports_path(&build, dm) else {
                return Err(format!(
                    "error: E-NOT-BUILT {name}: link dependency {dep} ({}) is not built; run `forge build -t {target} {dep}` first",
                    dep_lib_path(&build, dm).display()
                ));
            };
            deps.push(dep.clone());
            exported.extend(nm(&dep_path, &["-gUj"])?);
        }
        let message = judge(&m.name, target, &lib, &deps, &imports, &exported, &gaps)?;
        messages.push(message);
        checked += 1;
    }
    if checked == 0 && !names.is_empty() {
        return Err(format!(
            "error: check-links: none of [{}] names a dylib",
            names.join(", ")
        ));
    }
    for message in messages {
        println!("{message}");
    }
    Ok(())
}

/// Run llvm-nm and return its symbol names (the last whitespace field).
fn nm(path: &Path, flags: &[&str]) -> Result<BTreeSet<String>, String> {
    let out = Command::new("llvm-nm")
        .args(flags)
        .arg(path)
        .output()
        .map_err(|e| format!("error: cannot run llvm-nm: {e}"))?;
    if !out.status.success() {
        return Err(format!(
            "error: llvm-nm {flags:?} {} failed: {}",
            path.display(),
            String::from_utf8_lossy(&out.stderr).trim()
        ));
    }
    Ok(String::from_utf8_lossy(&out.stdout)
        .lines()
        .filter_map(|l| l.split_whitespace().last())
        .map(str::to_string)
        .collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set(symbols: &[&str]) -> BTreeSet<String> {
        symbols.iter().map(|s| s.to_string()).collect()
    }

    fn gaps(text: &str) -> GapFile {
        GapFile::parse(text, "test").expect("valid gap file")
    }

    fn two_provider_gaps() -> GapFile {
        gaps(
            r#"
[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = "dyld"
symbols = ["_dyld_get_image_header"]

[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = "Libc"
symbols = ["_abort", "_printf"]
"#,
        )
    }

    #[test]
    fn a_dependency_in_a_system_path_is_found_in_the_sysroot() {
        let m = crate::manifest::parse(
            r#"
name = "libdyld"
layer = "foundation"
license = "APSL-2.0"
state = "experimental"
kind = "dylib"
sources = ["libdyld/*.cpp"]
source_root = ""
install_name = "/usr/lib/system/libdyld.dylib"
install_path = "/usr/lib/system"
current_version = "1.0.0"
compatibility_version = "1.0.0"
reexports = []
umbrella = "System"
targets = ["arm64-graphyx"]
"#,
        )
        .expect("valid manifest");
        assert_eq!(
            dep_lib_path(Path::new("build/arm64-graphyx"), &m),
            Path::new("build/arm64-graphyx/sysroot/libdyld/usr/lib/system/libdyld.dylib")
        );
    }

    #[test]
    fn a_stub_stands_in_for_a_library_that_is_not_built() {
        let build = std::env::temp_dir().join(format!("forge-links-{}", std::process::id()));
        let m = crate::manifest::parse(
            r#"
name = "libdep"
layer = "foundation"
license = "BSD-2-Clause"
state = "experimental"
kind = "dylib"
sources = ["libdep/*.c"]
source_root = ""
install_name = "/usr/lib/libdep.dylib"
current_version = "1.0.0"
compatibility_version = "1.0.0"
reexports = []
umbrella = "System"
stub = "libdep.tbd"
targets = ["arm64-graphyx"]
"#,
        )
        .expect("valid manifest");
        let stub = build.join("sysroot/libdep/usr/lib/libdep.stub.dylib");
        let library = build.join("sysroot/libdep/usr/lib/libdep.dylib");
        std::fs::create_dir_all(stub.parent().expect("has a parent")).expect("mkdir");
        let neither = dep_exports_path(&build, &m);
        std::fs::write(&stub, "").expect("write");
        let only_stub = dep_exports_path(&build, &m);
        std::fs::write(&library, "").expect("write");
        let both = dep_exports_path(&build, &m);
        std::fs::remove_dir_all(&build).expect("cleanup");
        assert_eq!(neither, None);
        assert_eq!(only_stub, Some(stub));
        assert_eq!(both, Some(library));
    }

    #[test]
    fn a_stub_may_not_promise_more_than_the_library_has() {
        let holds = |promised: &[&str]| {
            stub_holds(
                "libdep",
                "arm64-graphyx",
                "libdep.tbd",
                &set(promised),
                &set(&["_a", "_b"]),
            )
        };
        assert!(holds(&["_a"]).is_ok());
        let err = holds(&["_a", "_c"]).expect_err("a stale stub fails");
        assert!(err.contains("E-STUB-STALE"), "{err}");
        assert!(err.contains("does not export: _c"), "{err}");
    }

    #[test]
    fn subset_check_reports_the_missing_name() {
        let imports: BTreeSet<String> = ["_a", "_b"].iter().map(|s| s.to_string()).collect();
        let exports: BTreeSet<String> = ["_a"].iter().map(|s| s.to_string()).collect();
        let missing: Vec<&String> = imports.difference(&exports).collect();
        assert_eq!(missing, vec![&String::from("_b")]);
    }

    #[test]
    fn listed_gaps_exactly_matching_remaining_symbols_pass() {
        let g = two_provider_gaps();
        let ok = judge(
            "libmalloc",
            "arm64-graphyx",
            "libsystem_malloc.dylib",
            &["libsyscall".into()],
            &set(&["_dyld_get_image_header", "_abort", "_printf", "_exported"]),
            &set(&["_exported"]),
            &g,
        )
        .expect("exact known gaps pass");
        assert!(ok.contains("3 known gaps [Libc: 2, dyld: 1]"), "{ok}");
        assert!(ok.contains("rest exported by [libsyscall]"), "{ok}");
    }

    #[test]
    fn new_symbol_fails_even_when_listed_gaps_match() {
        let g = two_provider_gaps();
        let err = judge(
            "libmalloc",
            "arm64-graphyx",
            "libsystem_malloc.dylib",
            &[],
            &set(&["_dyld_get_image_header", "_abort", "_printf", "_surprise"]),
            &set(&[]),
            &g,
        )
        .expect_err("new symbol fails");
        assert!(err.contains("E-LINKSUBSET"), "{err}");
        assert!(err.contains("imports _surprise"), "{err}");
        assert!(!err.contains("_abort"), "{err}");
    }

    #[test]
    fn resolved_gap_fails_as_stale() {
        let g = two_provider_gaps();
        let err = judge(
            "libmalloc",
            "arm64-graphyx",
            "libsystem_malloc.dylib",
            &[],
            &set(&["_dyld_get_image_header", "_abort"]),
            &set(&[]),
            &g,
        )
        .expect_err("stale gap fails");
        assert!(err.contains("E-GAP-STALE"), "{err}");
        assert!(err.contains("_printf (provider Libc)"), "{err}");
    }

    #[test]
    fn other_targets_and_components_do_not_supply_gaps() {
        let g = two_provider_gaps();
        let err = judge(
            "libmalloc",
            "x86_64-graphyx",
            "libsystem_malloc.dylib",
            &[],
            &set(&["_abort"]),
            &set(&[]),
            &g,
        )
        .expect_err("gap list is keyed by component and target");
        assert!(
            err.contains("E-LINKSUBSET") && err.contains("_abort"),
            "{err}"
        );
    }

    #[test]
    fn gap_file_rejects_duplicate_symbols_and_empty_entries() {
        let dup = r#"
[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = "Libc"
symbols = ["_abort"]

[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = "dyld"
symbols = ["_abort"]
"#;
        assert!(GapFile::parse(dup, "test").is_err());
        let empty = r#"
[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = ""
symbols = ["_abort"]
"#;
        assert!(GapFile::parse(empty, "test").is_err());
        let no_symbols = r#"
[[gap]]
component = "libmalloc"
target = "arm64-graphyx"
provider = "Libc"
symbols = []
"#;
        assert!(GapFile::parse(no_symbols, "test").is_err());
    }

    #[test]
    fn a_checked_component_may_not_ask_for_dynamic_lookup() {
        let manifest = |ldflags: &str| {
            crate::manifest::parse(&format!(
                "name = \"libhello\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\"]\n\
                 [flags.x86_64-graphyx]\nldflags = {ldflags}\n"
            ))
            .expect("manifest parses")
        };
        let ok = manifest("[\"-U\", \"_abort\"]");
        assert!(dynamic_lookup_refused("libhello", "x86_64-graphyx", &ok).is_ok());
        let blanket = manifest("[\"-undefined\", \"dynamic_lookup\"]");
        let err = dynamic_lookup_refused("libhello", "x86_64-graphyx", &blanket).unwrap_err();
        assert!(err.contains("E-DYNAMIC-LOOKUP"), "{err}");
        let gaps = GapFile::parse(
            "[[gap]]\ncomponent = \"libhello\"\ntarget = \"x86_64-graphyx\"\n\
             provider = \"Libc\"\nsymbols = [\"_printf\", \"_abort\"]\n",
            "test",
        )
        .unwrap();
        assert_eq!(
            gaps.link_allowance("libhello", "x86_64-graphyx"),
            vec!["_abort", "_printf"]
        );
        assert!(gaps.link_allowance("libhello", "arm64-graphyx").is_empty());
    }

    #[test]
    fn repository_gap_file_parses() {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Manifests/known-gaps.toml");
        let text = std::fs::read_to_string(&path).expect("known-gaps.toml is tracked");
        let g = GapFile::parse(&text, KNOWN_GAPS_PATH).expect("repository gap list is valid");
        let expected = g.expected("CoreFoundation", "x86_64-graphyx");
        assert!(!expected.is_empty());
        assert!(!expected.contains_key("libxpc"));
        assert!(g.expected("libmalloc", "x86_64-graphyx").is_empty());
        assert!(g.expected("libpthread", "arm64-graphyx").is_empty());
        assert!(g.expected("libpthread", "x86_64-graphyx").is_empty());
    }
}
