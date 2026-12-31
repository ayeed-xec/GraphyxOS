// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Framework parity: our declarations against Apple's public documentation
//! index, kept as names and counts only.
//!
//! `forge parity --framework foundation` reads the index over curl, counts the
//! `@interface` and `@protocol` declarations our headers supply, writes
//! `Docs/spec/parity/<framework>.md` and prints the table. `--check` compares
//! the supply now against a stored snapshot: a category that shrank or a
//! supplied name that disappeared is an error, a demand that grew is a
//! warning.
//!
//! `--sdk <path>` diffs our names against a locally installed macOS SDK, the
//! exact pinned surface of one release where the index only gives counts for
//! whatever generation it currently serves. Nothing is written: the SDK is
//! the developer's own copy, and only counts leave this run.

use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

const INDEX: &str = "https://developer.apple.com/tutorials/data/index/";
const SNAPSHOT_DIR: &str = "Docs/spec/parity";
const GENERATION: &str = "27.x index snapshot";
/// Types printed in this order; any other type the index grows follows,
/// alphabetically.
const DEMAND_ORDER: [&str; 7] = [
    "class",
    "protocol",
    "method",
    "property",
    "struct",
    "enum",
    "typealias",
];
const SUPPLY_KINDS: [&str; 2] = ["class", "protocol"];

struct Framework {
    /// The index name: `https://developer.apple.com/tutorials/data/index/<name>`.
    name: &'static str,
    /// The heading and snapshot name.
    title: &'static str,
    /// The component our headers belong to, when we have one.
    supply: Option<&'static str>,
}

const FRAMEWORKS: [Framework; 6] = [
    Framework {
        name: "foundation",
        title: "Foundation",
        supply: Some("Foundation"),
    },
    Framework {
        name: "appkit",
        title: "AppKit",
        // The prototype is archived and nothing supplies headers until the Wave 2
        // rewrite (ADR-53).
        supply: None,
    },
    Framework {
        name: "coregraphics",
        title: "CoreGraphics",
        supply: Some("CoreGraphics"),
    },
    Framework {
        name: "coretext",
        title: "CoreText",
        supply: Some("CoreText"),
    },
    Framework {
        name: "coredata",
        title: "Core Data",
        supply: None,
    },
    Framework {
        name: "quartzcore",
        title: "QuartzCore",
        supply: None,
    },
];

/// Our supply: declarations counted by kind, and the names behind the counts.
#[derive(Default)]
struct Supply {
    counts: BTreeMap<String, u64>,
    names: BTreeMap<String, BTreeSet<String>>,
}

impl Supply {
    /// Adds what a header declares. A category is an `@interface` too, and adds no class.
    fn add(&mut self, text: &str) {
        for (kind, name) in declarations(text) {
            let names = self.names.entry(kind.to_string()).or_default();
            names.insert(name);
            self.counts.insert(kind.to_string(), names.len() as u64);
        }
    }
}

/// What a stored snapshot says, read back for `--check`.
#[derive(Default)]
struct Snapshot {
    demand: BTreeMap<String, u64>,
    supply: BTreeMap<String, u64>,
    names: BTreeMap<String, BTreeSet<String>>,
}

/// `forge parity --framework <name>|all [--check]`.
pub fn run(tree: &Path, args: &[String]) -> Result<(), String> {
    let mut wanted: Vec<&Framework> = Vec::new();
    let mut all = false;
    let mut check = false;
    let mut sdk: Option<PathBuf> = None;
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.as_str() {
            "--framework" => {
                let name = rest.next().ok_or_else(|| {
                    String::from("error: E-CONFIG: parity: --framework needs a framework name")
                })?;
                if name == "all" {
                    all = true;
                } else {
                    let framework = FRAMEWORKS
                        .iter()
                        .find(|f| f.name == name.as_str())
                        .ok_or_else(|| {
                            format!("error: E-CONFIG: parity: unknown framework '{name}'")
                        })?;
                    if !wanted.iter().any(|w| w.name == framework.name) {
                        wanted.push(framework);
                    }
                }
            }
            "--check" => check = true,
            "--sdk" => {
                let path = rest.next().ok_or_else(|| {
                    String::from("error: E-CONFIG: parity: --sdk needs a path to a macOS SDK")
                })?;
                sdk = Some(PathBuf::from(path));
            }
            other => {
                return Err(format!(
                    "error: E-CONFIG: parity: unknown argument '{other}'"
                ))
            }
        }
    }
    if wanted.is_empty() && !all {
        return Err(String::from(
            "error: E-CONFIG: parity needs --framework <name>|all",
        ));
    }
    let dir = tree.join(SNAPSHOT_DIR);
    if all {
        for framework in &FRAMEWORKS {
            let present = !check || Snapshot::path(&dir, framework).is_file();
            if present && !wanted.iter().any(|w| w.name == framework.name) {
                wanted.push(framework);
            }
        }
        if wanted.is_empty() {
            return Err(format!(
                "error: E-PARITY: no snapshots in {} to check",
                dir.display()
            ));
        }
    }
    if let Some(sdk) = sdk {
        return sdk_report(tree, &sdk, &wanted);
    }
    if check {
        check_snapshots(tree, &dir, &wanted)
    } else {
        write_snapshots(tree, &dir, &wanted)
    }
}

impl Snapshot {
    fn path(dir: &Path, framework: &Framework) -> PathBuf {
        dir.join(format!("{}.md", framework.name))
    }
}

fn write_snapshots(tree: &Path, dir: &Path, wanted: &[&Framework]) -> Result<(), String> {
    let date = today();
    for framework in wanted {
        let demand = fetch_demand(framework)
            .map_err(|e| format!("error: E-PARITY: {}: {e}", framework.name))?;
        let supply = measure(tree, framework)?;
        let text = render(framework, &date, &demand, &supply);
        fs::create_dir_all(dir).map_err(|e| format!("error: E-PARITY: {}: {e}", dir.display()))?;
        let path = Snapshot::path(dir, framework);
        fs::write(&path, &text).map_err(|e| format!("error: E-PARITY: {}: {e}", path.display()))?;
        print!("{text}");
    }
    Ok(())
}

fn check_snapshots(tree: &Path, dir: &Path, wanted: &[&Framework]) -> Result<(), String> {
    let mut errors: Vec<String> = Vec::new();
    for framework in wanted {
        let path = Snapshot::path(dir, framework);
        let stored = read_snapshot(&path)?;
        let supply = measure(tree, framework)?;
        let mut failed = false;

        for kind in SUPPLY_KINDS {
            let had = stored.supply.get(kind).copied().unwrap_or(0);
            let now = supply.counts.get(kind).copied().unwrap_or(0);
            if now < had {
                errors.push(format!(
                    "error: E-PARITY: {}: {kind} supply decreased: {had} -> {now}",
                    framework.name
                ));
                failed = true;
            }
        }
        for (kind, names) in &stored.names {
            let now = supply.names.get(kind);
            for name in names {
                if !now.is_some_and(|set| set.contains(name)) {
                    errors.push(format!(
                        "error: E-PARITY: {}: supplied {kind} '{name}' is gone",
                        framework.name
                    ));
                    failed = true;
                }
            }
        }

        match fetch_demand(framework) {
            Ok(demand) => {
                for kind in ordered_types(&stored.demand) {
                    let had = stored.demand.get(&kind).copied().unwrap_or(0);
                    let now = demand.get(&kind).copied().unwrap_or(0);
                    if now > had {
                        println!(
                            "warning: {}: demand {kind} grew: {had} -> {now}",
                            framework.name
                        );
                    } else if now < had {
                        println!(
                            "warning: {}: demand {kind} fell: {had} -> {now}",
                            framework.name
                        );
                    }
                }
                for kind in ordered_types(&demand) {
                    if !stored.demand.contains_key(&kind) {
                        println!("warning: {}: demand type {kind} appeared", framework.name);
                    }
                }
            }
            Err(reason) => println!(
                "warning: {}: the index could not be read ({reason}); demand is the stored snapshot",
                framework.name
            ),
        }

        let class = supply.counts.get("class").copied().unwrap_or(0);
        let protocol = supply.counts.get("protocol").copied().unwrap_or(0);
        println!(
            "parity: {}: supply class {class}, protocol {protocol}{}",
            framework.name,
            if failed { " (REGRESSED)" } else { "" }
        );
    }
    if errors.is_empty() {
        Ok(())
    } else {
        Err(errors.join("\n"))
    }
}

fn ordered_types(counts: &BTreeMap<String, u64>) -> Vec<String> {
    let mut types: Vec<String> = DEMAND_ORDER
        .iter()
        .filter(|kind| counts.contains_key(**kind))
        .map(|kind| kind.to_string())
        .collect();
    for kind in counts.keys() {
        if !DEMAND_ORDER.iter().any(|ordered| ordered == kind) {
            types.push(kind.clone());
        }
    }
    types
}

fn render(
    framework: &Framework,
    date: &str,
    demand: &BTreeMap<String, u64>,
    supply: &Supply,
) -> String {
    let mut out = String::new();
    out.push_str("<!-- SPDX-License-Identifier: BSD-2-Clause -->\n");
    out.push_str("<!-- Copyright (c) 2026 The GRAPHYX Authors -->\n\n");
    out.push_str(&format!("# Parity: {}\n\n", framework.title));
    out.push_str(&format!("Generation: {GENERATION} {date}\n\n"));
    out.push_str(
        "Demand counts nodes of Apple's public documentation index by type. Supply counts the \
         `@interface` and `@protocol` declarations in our headers under \
         the component's `include/` and in the pristine seed its manifest names. Names and counts only.\n\n",
    );

    out.push_str("## Demand\n\n| type | count |\n| --- | ---: |\n");
    for kind in ordered_types(demand) {
        out.push_str(&format!(
            "| {kind} | {} |\n",
            demand.get(&kind).copied().unwrap_or(0)
        ));
    }
    let total: u64 = demand.values().sum();
    out.push_str(&format!("| total | {total} |\n\n"));

    out.push_str("## Supply\n\n| declaration | count |\n| --- | ---: |\n");
    let mut supplied = 0;
    for kind in SUPPLY_KINDS {
        let count = supply.counts.get(kind).copied().unwrap_or(0);
        supplied += count;
        out.push_str(&format!("| {kind} | {count} |\n"));
    }
    out.push_str(&format!("| total | {supplied} |\n\n"));

    out.push_str("## Gap\n\n| kind | demand | supply | gap |\n| --- | ---: | ---: | ---: |\n");
    for kind in SUPPLY_KINDS {
        let wanted = demand.get(kind).copied().unwrap_or(0);
        let have = supply.counts.get(kind).copied().unwrap_or(0);
        out.push_str(&format!(
            "| {kind} | {wanted} | {have} | {} |\n",
            wanted.saturating_sub(have)
        ));
    }
    out.push('\n');

    out.push_str("## Supplied names\n\n");
    for kind in SUPPLY_KINDS {
        let names = supply.names.get(kind);
        let joined = names
            .map(|set| set.iter().cloned().collect::<Vec<_>>().join(" "))
            .unwrap_or_default();
        out.push_str(&format!("{kind}: {joined}\n"));
    }
    out
}

fn read_snapshot(path: &Path) -> Result<Snapshot, String> {
    let text = fs::read_to_string(path).map_err(|e| {
        format!(
            "error: E-PARITY: {}: {e} (run forge parity --framework <name> to write it)",
            path.display()
        )
    })?;
    let mut snapshot = Snapshot::default();
    let mut section = String::new();
    for line in text.lines() {
        if let Some(heading) = line.strip_prefix("## ") {
            section = heading.trim().to_string();
            continue;
        }
        match section.as_str() {
            "Demand" | "Supply" => {
                if let Some((kind, count)) = table_row(line) {
                    if section == "Demand" {
                        snapshot.demand.insert(kind, count);
                    } else {
                        snapshot.supply.insert(kind, count);
                    }
                }
            }
            "Supplied names" => {
                let mut found = None;
                for kind in SUPPLY_KINDS {
                    if let Some(rest) = line.strip_prefix(&format!("{kind}: ")) {
                        found = Some((kind, rest));
                    }
                }
                if let Some((kind, rest)) = found {
                    let set = snapshot.names.entry(kind.to_string()).or_default();
                    for name in rest.split_whitespace() {
                        set.insert(name.to_string());
                    }
                }
            }
            _ => {}
        }
    }
    if snapshot.demand.is_empty() || snapshot.supply.is_empty() {
        return Err(format!(
            "error: E-PARITY: {} is not a parity snapshot",
            path.display()
        ));
    }
    Ok(snapshot)
}

fn table_row(line: &str) -> Option<(String, u64)> {
    let cells: Vec<&str> = line.trim().strip_prefix('|')?.split('|').collect();
    if cells.len() < 2 {
        return None;
    }
    let kind = cells[0].trim();
    if kind.is_empty() || kind == "total" || kind == "type" || kind == "declaration" {
        return None;
    }
    let count: u64 = cells[1].trim().parse().ok()?;
    Some((kind.to_string(), count))
}

/// Every node of the index that has both a title and a type, counted by type.
fn count_nodes(value: &serde_json::Value, counts: &mut BTreeMap<String, u64>) {
    match value {
        serde_json::Value::Object(map) => {
            if let (Some(serde_json::Value::String(title)), Some(serde_json::Value::String(kind))) =
                (map.get("title"), map.get("type"))
            {
                if !title.is_empty() {
                    *counts.entry(kind.clone()).or_insert(0) += 1;
                }
            }
            for child in map.values() {
                count_nodes(child, counts);
            }
        }
        serde_json::Value::Array(items) => {
            for item in items {
                count_nodes(item, counts);
            }
        }
        _ => {}
    }
}

fn fetch_demand(framework: &Framework) -> Result<BTreeMap<String, u64>, String> {
    let url = format!("{INDEX}{}", framework.name);
    let output = Command::new("curl")
        .args(["-fsSL", "--retry", "2", "--max-time", "120", &url])
        .output()
        .map_err(|e| format!("curl is required to read {url}: {e}"))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        return Err(format!(
            "curl {url} exited {}: {}",
            output.status,
            stderr.trim()
        ));
    }
    let index: serde_json::Value = serde_json::from_slice(&output.stdout)
        .map_err(|e| format!("the index at {url} is not JSON: {e}"))?;
    let mut counts = BTreeMap::new();
    count_nodes(&index, &mut counts);
    if counts.is_empty() {
        return Err(format!("the index at {url} had no titled nodes"));
    }
    Ok(counts)
}

/// The manifest of the component named `dir`, whose sources and `[vendored]`
/// path say where its headers are (Docs/DESIGN.md 3.2).
fn component(tree: &Path, dir: &str) -> Result<crate::manifest::Manifest, String> {
    let home = Path::new("Manifests").join(dir);
    let file = tree.join(&home).join("manifest.toml");
    let text = fs::read_to_string(&file)
        .map_err(|e| format!("error: E-PARITY: cannot read {}: {e}", file.display()))?;
    let mut manifest = crate::manifest::parse(&text)?;
    manifest.dir = home;
    Ok(manifest)
}

fn measure(tree: &Path, framework: &Framework) -> Result<Supply, String> {
    let mut supply = Supply::default();
    if let Some(dir) = framework.supply {
        let manifest = component(tree, dir)?;
        let include = tree.join(manifest.source_dir()).join("include");
        let vendored = Some(&manifest.vendored.path)
            .filter(|path| !path.is_empty())
            .map(|path| tree.join(path));
        if !include.is_dir() && vendored.is_none() {
            return Err(format!(
                "error: E-PARITY: {}: {} is not a directory and its manifest names no \
                 [vendored] path",
                framework.name,
                include.display()
            ));
        }
        let mut files = Vec::new();
        headers(&include, 0, &mut files);
        if let Some(vendored) = &vendored {
            headers(vendored, 0, &mut files);
        }
        for file in files {
            let bytes =
                fs::read(&file).map_err(|e| format!("error: E-PARITY: {}: {e}", file.display()))?;
            let text = String::from_utf8_lossy(&bytes);
            supply.add(&text);
        }
    }
    for kind in SUPPLY_KINDS {
        supply.counts.entry(kind.to_string()).or_insert(0);
    }
    Ok(supply)
}

fn headers(root: &Path, depth: usize, out: &mut Vec<PathBuf>) {
    if depth > 16 {
        return;
    }
    let Ok(entries) = fs::read_dir(root) else {
        return;
    };
    let mut entries: Vec<_> = entries.flatten().collect();
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let Ok(kind) = entry.file_type() else {
            continue;
        };
        if kind.is_symlink() {
            continue;
        }
        let path = entry.path();
        if kind.is_dir() {
            if !entry.file_name().to_string_lossy().starts_with('.') {
                headers(&path, depth + 1, out);
            }
        } else if is_header(&path) {
            out.push(path);
        }
    }
}

fn is_header(path: &Path) -> bool {
    path.extension()
        .and_then(|extension| extension.to_str())
        .is_some_and(|extension| {
            ["h", "hh", "hpp", "hxx"]
                .iter()
                .any(|suffix| extension.eq_ignore_ascii_case(suffix))
        })
}

/// `@interface <name>` and `@protocol <name>` in a header's text, with the
/// category, protocol conformance and trailing brace stripped from the name.
fn declarations(text: &str) -> Vec<(&'static str, String)> {
    let mut found = Vec::new();
    for line in text.lines() {
        let trimmed = line.trim_start();
        if trimmed.starts_with("//") || trimmed.starts_with("/*") || trimmed.starts_with('*') {
            continue;
        }
        for (token, kind) in [("@interface", "class"), ("@protocol", "protocol")] {
            let mut from = 0;
            while let Some(offset) = line[from..].find(token) {
                let at = from + offset;
                let after = at + token.len();
                let boundary = line[..at]
                    .chars()
                    .next_back()
                    .is_none_or(|c| !(c.is_alphanumeric() || c == '_'));
                if boundary && line[after..].starts_with(char::is_whitespace) {
                    if let Some(name) = name_after(&line[after..]) {
                        found.push((kind, name));
                    }
                }
                from = after;
            }
        }
    }
    found
}

fn name_after(rest: &str) -> Option<String> {
    let name: String = rest
        .trim_start()
        .chars()
        .take_while(|c| c.is_alphanumeric() || *c == '_' || *c == '$')
        .collect();
    (!name.is_empty()).then_some(name)
}

fn today() -> String {
    Command::new("date")
        .arg("+%Y-%m-%d")
        .output()
        .ok()
        .filter(|output| output.status.success())
        .map(|output| String::from_utf8_lossy(&output.stdout).trim().to_string())
        .filter(|date| !date.is_empty())
        .unwrap_or_else(|| String::from("unknown"))
}

/// The release an SDK belongs to, from `SDKSettings.json`, falling back to the
/// directory name (`MacOSX26.2.sdk`).
fn sdk_version(sdk: &Path) -> String {
    if let Ok(bytes) = fs::read(sdk.join("SDKSettings.json")) {
        let value: serde_json::Value = serde_json::from_slice(&bytes).unwrap_or_default();
        for key in ["Version", "PlatformVersion"] {
            if let Some(version) = value.get(key).and_then(|v| v.as_str()) {
                if !version.is_empty() {
                    return version.to_string();
                }
            }
        }
    }
    sdk.file_name()
        .and_then(|name| name.to_str())
        .map(|name| name.trim_end_matches(".sdk").to_string())
        .unwrap_or_else(|| String::from("unknown"))
}

/// `--sdk <path>`: the names one installed SDK declares, diffed against ours.
/// A framework we do not supply is reported with its SDK count and no diff,
/// because everything in it is missing.
fn sdk_report(tree: &Path, sdk: &Path, wanted: &[&Framework]) -> Result<(), String> {
    let frameworks = sdk.join("System/Library/Frameworks");
    if !frameworks.is_dir() {
        return Err(format!(
            "error: E-PARITY: {} has no System/Library/Frameworks; it is not an SDK",
            sdk.display()
        ));
    }
    println!(
        "parity-sdk: {} (SDK version {})",
        sdk.display(),
        sdk_version(sdk)
    );
    let mut missing_total: BTreeMap<String, u64> = BTreeMap::new();
    for framework in wanted {
        let root = frameworks.join(format!("{}.framework", framework.title.replace(' ', "")));
        if !root.is_dir() {
            println!("parity-sdk: {}: not part of this SDK", framework.name);
            continue;
        }
        let mut names: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
        for file in sdk_headers(&root, 0) {
            let Ok(bytes) = fs::read(&file) else {
                continue;
            };
            let text = String::from_utf8_lossy(&bytes);
            for (kind, name) in declarations(&text) {
                names.entry(kind.to_string()).or_default().insert(name);
            }
        }
        let count = |kind: &str| names.get(kind).map_or(0, BTreeSet::len) as u64;
        let (sdk_class, sdk_protocol) = (count("class"), count("protocol"));
        let supply = measure(tree, framework)?;
        let ours = supply.names.get("class");
        let mut missing: Vec<&str> = names
            .get("class")
            .map(|set| {
                set.iter()
                    .filter(|name| !ours.is_some_and(|o| o.contains(*name)))
                    .map(String::as_str)
                    .collect()
            })
            .unwrap_or_default();
        missing.sort_unstable();
        *missing_total.entry(String::from("class")).or_insert(0) += missing.len() as u64;
        let ours_protocol = supply.names.get("protocol");
        let missing_protocol = names.get("protocol").map_or(0, |set| {
            set.iter()
                .filter(|name| !ours_protocol.is_some_and(|o| o.contains(*name)))
                .count()
        }) as u64;
        *missing_total.entry(String::from("protocol")).or_insert(0) += missing_protocol;

        println!(
            "parity-sdk: {}: SDK class {sdk_class}, protocol {sdk_protocol}; \
             supplied class {ours_class}, protocol {ours_protocol}; \
             missing class {missing_class}, protocol {missing_protocol}",
            framework.name,
            ours_class = supply.counts.get("class").copied().unwrap_or(0),
            ours_protocol = supply.counts.get("protocol").copied().unwrap_or(0),
            missing_class = missing.len(),
        );
        const SHOWN: usize = 12;
        if !missing.is_empty() {
            let shown: Vec<&str> = missing.iter().take(SHOWN).copied().collect();
            let rest = missing.len().saturating_sub(shown.len());
            if rest == 0 {
                println!(
                    "parity-sdk: {}: missing {}",
                    framework.name,
                    shown.join(" ")
                );
            } else {
                println!(
                    "parity-sdk: {}: missing {} ... ({rest} more)",
                    framework.name,
                    shown.join(" ")
                );
            }
        }
    }
    println!(
        "parity-sdk: total missing class {}, protocol {}",
        missing_total.get("class").copied().unwrap_or(0),
        missing_total.get("protocol").copied().unwrap_or(0)
    );
    Ok(())
}

/// Headers under an SDK framework bundle, following symlinks: `Headers` is a
/// link into `Versions/<x>/Headers` in a real SDK.
fn sdk_headers(root: &Path, depth: usize) -> Vec<PathBuf> {
    let mut found = Vec::new();
    if depth > 4 {
        return found;
    }
    let Ok(entries) = fs::read_dir(root) else {
        return found;
    };
    let mut entries: Vec<_> = entries.flatten().collect();
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let path = entry.path();
        let Ok(metadata) = fs::metadata(&path) else {
            continue;
        };
        if metadata.is_dir() {
            found.extend(sdk_headers(&path, depth + 1));
        } else if metadata.is_file() && is_header(&path) {
            found.push(path);
        }
    }
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_category_adds_no_class() {
        let mut supply = Supply::default();
        supply.add("@interface NSArray : NSObject\n@end\n@interface NSArray (More)\n@end\n");
        supply.add("@interface NSArray (Other)\n@end\n@interface NSSet : NSObject\n@end\n");
        assert_eq!(supply.counts.get("class"), Some(&2));
        assert_eq!(supply.counts.get("protocol"), None);
    }
}
