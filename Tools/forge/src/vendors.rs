// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use serde::Deserialize;
use std::path::Path;
use std::process::Command;

#[derive(Deserialize)]
pub struct Vendors {
    #[serde(default)]
    vendor: Vec<Vendor>,
}

#[derive(Deserialize)]
pub struct Vendor {
    name: String,
    path: String,
    #[serde(default)]
    upstream: String,
    #[serde(default)]
    tag: String,
    #[serde(default)]
    commit: String,
    #[serde(default)]
    tree: String,
    #[serde(default)]
    license: String,
    #[serde(default)]
    provenance: String,
    #[serde(default)]
    patches: String,
    #[serde(default)]
    subdirs: Vec<String>,
    #[serde(default)]
    prune: Vec<String>,
    #[serde(default)]
    unused: Vec<String>,
    #[serde(default)]
    fetch: bool,
}

pub fn check(tree_root: &Path) -> Result<(), String> {
    let text = std::fs::read_to_string(tree_root.join("VENDORS"))
        .map_err(|e| format!("error: cannot read VENDORS: {e}"))?;
    let parsed = parse(&text).map_err(|e| format!("error: VENDORS: {e}"))?;

    let mut failures = Vec::new();
    let mut checked = 0;
    for v in &parsed.vendor {
        if v.tag.is_empty() {
            failures.push(format!("{}: no tag", v.name));
        }
        if !looks_like_sha(&v.commit) && !(v.tag == "none" && v.commit == "none") {
            failures.push(format!(
                "{}: commit '{}' is not a 40-hex id (only tag 'none' with commit 'none' may pin by tree id, ADR-51)",
                v.name, v.commit
            ));
        }
        if let Err(id) = crate::license::verdict(&v.license) {
            failures.push(format!(
                "{}: license '{}' is not accepted ('{id}', SYSTEM-DESIGN.md 2.1)",
                v.name, v.license
            ));
        }
        failures.extend(provenance_failures(tree_root, v));
        // A fetched tree's pruned paths must stay out of its download in
        // build/vendor as much as a committed tree's out of git (ADR-37).
        failures.extend(prune_failures(tree_root, v));
        failures.extend(unused_failures(tree_root, v));
        if v.fetch {
            continue;
        }
        if !looks_like_sha(&v.tree) {
            failures.push(format!("{}: tree '{}' is not a 40-hex id", v.name, v.tree));
            continue;
        }
        if !v.patches.is_empty() && !tree_root.join(&v.patches).is_dir() {
            failures.push(format!(
                "{}: patches directory '{}' does not exist",
                v.name, v.patches
            ));
        }
        let spec = match v.subdirs.as_slice() {
            [] => format!("HEAD:{}", v.path),
            [sub] => format!("HEAD:{}/{}", v.path, sub),
            _ => {
                failures.push(format!(
                    "{}: subdirs lists more than one path, but tree is a single id",
                    v.name
                ));
                continue;
            }
        };
        match git_tree(tree_root, &spec) {
            Some(got) if got == v.tree => checked += 1,
            Some(got) => failures.push(format!(
                "{}: {spec} is {got}, pinned {} for {}",
                v.name,
                v.tree,
                if v.tag == "none" {
                    "the tree id"
                } else {
                    &v.tag
                }
            )),
            None => failures.push(format!("{}: cannot read {spec} from git", v.name)),
        }
    }

    if failures.is_empty() {
        println!(
            "vendors gate OK: {checked} vendored trees match their pins; \
             {} provenance files match VENDORS",
            parsed.vendor.len()
        );
        return Ok(());
    }
    let mut lines: Vec<String> = failures
        .iter()
        .map(|f| format!("error: vendors check: {f}"))
        .collect();
    lines.push(
        "       (SYSTEM-DESIGN.md S01 / ADR-10: vendored trees stay pristine; \
         ADR-17: generated files stay pruned; 2.1 / ADR-37: the provenance file repeats the pin)"
            .to_string(),
    );
    Err(lines.join("\n"))
}

/// `forge vendors import <name> --tag <tag>` (S01): replaces a committed vendored
/// tree with the upstream tree at `tag`, drops the `prune` paths and writes
/// the new tag, commit and tree into VENDORS. The tree and VENDORS are staged
/// for review and commit; patches may need refreshing against the new tree.
/// Everything that can refuse the import is checked before the tree changes:
/// the tag, the VENDORS entry, and uncommitted changes in the tree or in
/// VENDORS, so nothing unsaved is replaced.
pub fn import(tree_root: &Path, name: &str, tag: &str) -> Result<(), String> {
    check_tag(tag)?;
    let vendors_path = tree_root.join("VENDORS");
    let text = std::fs::read_to_string(&vendors_path)
        .map_err(|e| format!("error: cannot read VENDORS: {e}"))?;
    let parsed = parse(&text).map_err(|e| format!("error: VENDORS: {e}"))?;
    let v = parsed
        .vendor
        .iter()
        .find(|v| v.name == name)
        .ok_or_else(|| format!("error: E-VENDOR: VENDORS has no entry named '{name}'"))?;
    if v.fetch {
        return Err(format!(
            "error: E-VENDOR: {name} is downloaded by pin (fetch = true), not committed; change its tag and commit in VENDORS"
        ));
    }
    let (dest, source_sub) = match v.subdirs.as_slice() {
        [] => (v.path.clone(), None),
        [sub] => (format!("{}/{sub}", v.path), Some(sub.as_str())),
        _ => {
            return Err(format!(
                "error: E-VENDOR: {name} lists more than one subdir, but its tree is a single id"
            ))
        }
    };
    let pin = |tag: &str, commit: &str, tree: &str| {
        set_pin(
            &text,
            name,
            &[("tag", tag), ("commit", commit), ("tree", tree)],
        )
    };
    pin(tag, "", "")?;
    let provenance = tree_root.join(&v.provenance);
    let record = std::fs::read_to_string(&provenance)
        .map_err(|e| format!("error: E-VENDOR: cannot read {}: {e}", v.provenance))?;
    set_provenance(&record, &v.provenance, tag, "")?;
    // VENDORS and the provenance file are staged with the tree, so an
    // unrelated edit to either would be staged too.
    for path in [dest.as_str(), "VENDORS", v.provenance.as_str()] {
        let dirty = git(tree_root, &["status", "--porcelain", "--", path])?;
        if !dirty.is_empty() {
            return Err(format!(
                "error: E-VENDOR: {path} has uncommitted changes; commit or move them first\n{dirty}"
            ));
        }
    }
    git(
        tree_root,
        &[
            "fetch",
            "--quiet",
            "--no-tags",
            "--depth",
            "1",
            &v.upstream,
            &format!("refs/tags/{tag}"),
        ],
    )?;
    let commit = git(tree_root, &["rev-parse", "FETCH_HEAD^{commit}"])?;
    let source = match source_sub {
        Some(sub) => format!("{commit}:{sub}"),
        None => format!("{commit}^{{tree}}"),
    };
    if git(tree_root, &["cat-file", "-t", &source])? != "tree" {
        return Err(format!(
            "error: E-VENDOR: {source} is not a directory in {tag}"
        ));
    }
    git(
        tree_root,
        &["rm", "-r", "-q", "--ignore-unmatch", "--", &dest],
    )?;
    git(
        tree_root,
        &["read-tree", &format!("--prefix={dest}/"), "-u", &source],
    )?;
    for rel in &v.prune {
        git(
            tree_root,
            &[
                "rm",
                "-r",
                "-q",
                "-f",
                "--ignore-unmatch",
                "--",
                &format!("{}/{rel}", v.path),
            ],
        )?;
    }
    let tree = git(tree_root, &["write-tree", &format!("--prefix={dest}/")])?;
    std::fs::write(&vendors_path, pin(tag, &commit, &tree)?)
        .map_err(|e| format!("error: write VENDORS: {e}"))?;
    std::fs::write(
        &provenance,
        set_provenance(&record, &v.provenance, tag, &commit)?,
    )
    .map_err(|e| format!("error: write {}: {e}", v.provenance))?;
    git(tree_root, &["add", "--", "VENDORS", &v.provenance])?;
    let next = if v.patches.is_empty() {
        String::from("review and commit")
    } else {
        format!(
            "check that the series in {} still applies, then commit",
            v.patches
        )
    };
    println!(
        "vendors: {name} is now {tag} (commit {commit}, tree {tree}); {dest}, VENDORS and {} are staged; {next}.",
        v.provenance
    );
    Ok(())
}

/// `--tag` ends up inside a fetch refspec, where `v2:refs/heads/x` would
/// write a branch; only a name git accepts as a tag gets that far.
fn check_tag(tag: &str) -> Result<(), String> {
    let valid = !tag.is_empty()
        && !tag.starts_with('-')
        && !tag.contains(':')
        && Command::new("git")
            .args(["check-ref-format", &format!("refs/tags/{tag}")])
            .status()
            .is_ok_and(|s| s.success());
    if valid {
        Ok(())
    } else {
        Err(format!(
            "error: E-VENDOR: '{tag}' is not a tag name (git check-ref-format)"
        ))
    }
}

/// VENDORS with the named entry's keys set to new values, everything else
/// (comments, alignment, other entries) as it was.
fn set_pin(text: &str, name: &str, values: &[(&str, &str)]) -> Result<String, String> {
    let mut out = String::new();
    let mut inside = false;
    let mut set = 0;
    let named = format!("\"{name}\"");
    for line in text.lines() {
        if line.trim() == "[[vendor]]" {
            inside = false;
        }
        let key = line.split('=').next().unwrap_or_default().trim();
        if key == "name" && line.split('=').nth(1).map(str::trim) == Some(named.as_str()) {
            inside = true;
        }
        match values.iter().find(|(k, _)| inside && *k == key) {
            Some((_, new)) => {
                let lead = &line[..line.find('=').unwrap_or(0)];
                out.push_str(&format!("{lead}= \"{new}\"\n"));
                set += 1;
            }
            None => {
                out.push_str(line);
                out.push('\n');
            }
        }
    }
    if set != values.len() {
        return Err(format!(
            "error: E-VENDOR: VENDORS entry '{name}' lacks one of the keys {}",
            values
                .iter()
                .map(|(k, _)| *k)
                .collect::<Vec<_>>()
                .join(", ")
        ));
    }
    Ok(out)
}

/// The provenance file with its tag and commit lines set to the new pin and
/// every other line as it was.
fn set_provenance(text: &str, file: &str, tag: &str, commit: &str) -> Result<String, String> {
    let mut out = String::new();
    let mut set = 0;
    for line in text.lines() {
        if line.starts_with("* Tag: ") {
            out.push_str(&format!("* Tag: {tag}\n"));
            set += 1;
        } else if line.starts_with("* Commit: ") {
            out.push_str(&format!("* Commit: {commit}\n"));
            set += 1;
        } else {
            out.push_str(line);
            out.push('\n');
        }
    }
    if set != 2 {
        return Err(format!(
            "error: E-VENDOR: {file} needs exactly one '* Tag:' and one '* Commit:' line"
        ));
    }
    Ok(out)
}

fn git(tree_root: &Path, args: &[&str]) -> Result<String, String> {
    let out = Command::new("git")
        .arg("-C")
        .arg(tree_root)
        .args(args)
        .output()
        .map_err(|e| format!("error: cannot run git: {e}"))?;
    if !out.status.success() {
        return Err(format!(
            "error: E-VENDOR: git {} failed: {}",
            args.join(" "),
            String::from_utf8_lossy(&out.stderr).trim()
        ));
    }
    Ok(String::from_utf8_lossy(&out.stdout).trim().to_string())
}

/// Prefixes of the trees pinned in VENDORS, for callers that must skip them.
/// A tree without a VENDORS file (a `forge --root` fixture) pins nothing.
pub fn paths(tree_root: &Path) -> Result<Vec<String>, String> {
    if !tree_root.join("VENDORS").is_file() {
        return Ok(Vec::new());
    }
    let text = std::fs::read_to_string(tree_root.join("VENDORS"))
        .map_err(|e| format!("cannot read VENDORS: {e}"))?;
    let parsed = parse(&text)?;
    Ok(parsed.vendor.into_iter().map(|v| v.path).collect())
}

/// The text of `VENDORS` with the entries of these names and nothing else, so that a change to
/// another entry is no change for who reads it.
pub fn only(tree_root: &Path, names: &[String]) -> Result<String, String> {
    let text = std::fs::read_to_string(tree_root.join("VENDORS"))
        .map_err(|e| format!("error: cannot read VENDORS: {e}"))?;
    let mut kept = String::new();
    for name in names {
        let entry = text
            .split("[[vendor]]\n")
            .skip(1)
            .find(|entry| {
                parse(&format!("[[vendor]]\n{entry}"))
                    .is_ok_and(|v| v.vendor.iter().any(|v| v.name == *name))
            })
            .ok_or_else(|| format!("error: E-VENDOR: VENDORS has no entry named '{name}'"))?;
        kept.push_str(&format!("[[vendor]]\n{}\n\n", entry.trim_end()));
    }
    Ok(kept)
}

/// A committed vendored tree and the patch series applied to its build copy.
pub struct Pin {
    pub path: String,
    pub tree: String,
    pub patches: String,
    /// Folders at the top of the tree that no build copy gets.
    pub unused: Vec<String>,
}

/// The committed pin whose tree holds the tree-relative path `rel`, if any.
pub fn pin_for(tree_root: &Path, rel: &str) -> Result<Option<Pin>, String> {
    if !tree_root.join("VENDORS").is_file() {
        return Ok(None);
    }
    let text = std::fs::read_to_string(tree_root.join("VENDORS"))
        .map_err(|e| format!("error: cannot read VENDORS: {e}"))?;
    let parsed = parse(&text).map_err(|e| format!("error: VENDORS: {e}"))?;
    Ok(parsed
        .vendor
        .into_iter()
        .filter(|v| !v.fetch)
        .find(|v| rel == v.path || rel.starts_with(&format!("{}/", v.path)))
        .map(|v| Pin {
            path: v.path,
            tree: v.tree,
            patches: v.patches,
            unused: v.unused,
        }))
}

fn parse(text: &str) -> Result<Vendors, String> {
    let vendors: Vendors = toml::from_str(text).map_err(|e| e.to_string())?;
    if vendors.vendor.is_empty() {
        return Err("no [[vendor]] entries".to_string());
    }
    Ok(vendors)
}

fn looks_like_sha(id: &str) -> bool {
    id.len() == 40 && id.chars().all(|c| c.is_ascii_hexdigit())
}

fn prune_failures(tree_root: &Path, v: &Vendor) -> Vec<String> {
    // A `prune` path is relative to the entry's `path`, not to the pinned tree:
    // import writes `<subdir>/file` for a tree it fetched into `path` (ADR-17).
    let mut failures = Vec::new();
    for rel in &v.prune {
        if rel.is_empty() || rel.starts_with('/') || rel.split('/').any(|c| c == "..") {
            failures.push(format!(
                "{}: prune path '{rel}' must stay inside '{}'",
                v.name, v.path
            ));
        } else if tree_root.join(&v.path).join(rel).exists() {
            failures.push(format!(
                "{}: prune path '{rel}' reappeared; a pruned path must stay out of the tree (ADR-17)",
                v.name
            ));
        }
    }
    failures
}

/// Whether `name`, as it stands, is that of a folder right under `tree`.
pub fn is_folder_at_the_top(tree: &Path, name: &str) -> bool {
    // The entry itself is compared: a file system may take names that differ in case for one.
    std::fs::read_dir(tree).is_ok_and(|entries| {
        entries
            .flatten()
            .any(|entry| entry.file_name() == name && entry.path().is_dir())
    })
}

/// A name in `unused` is a folder right under the entry's `path`; one that is
/// not there, or a longer path, would leave nothing out without a word.
fn unused_failures(tree_root: &Path, v: &Vendor) -> Vec<String> {
    if !v.unused.is_empty() && v.patches.is_empty() {
        return vec![format!(
            "{}: 'unused' without 'patches': no build copy is made of this tree",
            v.name
        )];
    }
    v.unused
        .iter()
        .filter(|name| !is_folder_at_the_top(&tree_root.join(&v.path), name))
        .map(|name| {
            format!(
                "{}: unused '{name}' is no folder at the top of '{}'",
                v.name, v.path
            )
        })
        .collect()
}

/// SYSTEM-DESIGN.md 2.1: every vendored tree has a provenance file, and
/// `provenance` names it. VENDORS stays the one record of the pin, so the file
/// must repeat it, once each, as `* <label>: <value>` lines (ADR-37). The
/// upstream URL, tag and commit are the whole rest of the line, as
/// Tools/toolchain/llvm/fetch.sh reads them; the licence and the patch
/// directory may be followed by ` (` and a note, as the LLVM record's licence
/// is. A tree without patches may leave out the patch line; if it has one, it
/// says `none`.
fn provenance_failures(tree_root: &Path, v: &Vendor) -> Vec<String> {
    let file = &v.provenance;
    if file.is_empty() || file.starts_with('/') || file.split('/').any(|c| c == "..") {
        return vec![format!(
            "{}: provenance '{file}' must name a provenance file in the tree",
            v.name
        )];
    }
    let text = match std::fs::read_to_string(tree_root.join(file)) {
        Ok(text) => text,
        Err(e) => return vec![format!("{}: cannot read {file}: {e}", v.name)],
    };
    let patches = if v.patches.is_empty() {
        "none"
    } else {
        v.patches.as_str()
    };
    let mut failures = Vec::new();
    for (label, want, noted, required) in [
        ("Upstream URL", v.upstream.as_str(), false, true),
        ("Tag", v.tag.as_str(), false, true),
        ("Commit", v.commit.as_str(), false, true),
        ("License", v.license.as_str(), true, true),
        ("Local patches", patches, true, !v.patches.is_empty()),
    ] {
        let values: Vec<&str> = text
            .lines()
            .filter_map(|line| {
                line.strip_prefix("* ")?
                    .strip_prefix(label)?
                    .strip_prefix(": ")
            })
            .collect();
        match values.as_slice() {
            [got] => {
                let note = got
                    .strip_prefix(want)
                    .is_some_and(|rest| rest.is_empty() || (noted && rest.starts_with(" (")));
                if !note {
                    failures.push(format!(
                        "{}: {file} gives {label} '{got}', VENDORS '{want}'",
                        v.name
                    ));
                }
            }
            [] if !required => {}
            [] => failures.push(format!("{}: {file} has no '* {label}:' line", v.name)),
            _ => failures.push(format!(
                "{}: {file} has {} '* {label}:' lines; one names the pin",
                v.name,
                values.len()
            )),
        }
    }
    failures
}

fn git_tree(tree_root: &Path, spec: &str) -> Option<String> {
    let out = Command::new("git")
        .arg("-C")
        .arg(tree_root)
        .args(["rev-parse", spec])
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    let id = String::from_utf8_lossy(&out.stdout).trim().to_string();
    looks_like_sha(&id).then_some(id)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    const MINIMAL: &str = r#"
[[vendor]]
name   = "xnu"
path   = "Kernel/xnu"
tag    = "xnu-1"
commit = "ac9718fb1af618d5ce8678d0dc6e8a58f252216f"
tree   = "cba06fba7c9d041633c55cfa3e3130fc367a5a1b"
"#;

    #[test]
    fn minimal_entry_parses() {
        let v = parse(MINIMAL).unwrap();
        assert_eq!(v.vendor.len(), 1);
        assert_eq!(v.vendor[0].name, "xnu");
        assert!(!v.vendor[0].fetch);
    }

    #[test]
    fn entry_without_path_is_a_schema_error() {
        assert!(parse("[[vendor]]\nname = \"x\"\n").is_err());
    }

    #[test]
    fn empty_file_is_an_error() {
        assert!(parse("").is_err());
    }

    #[test]
    fn commit_and_tree_must_be_full_ids() {
        assert!(looks_like_sha("ac9718fb1af618d5ce8678d0dc6e8a58f252216f"));
        assert!(!looks_like_sha("ac9718f"));
        assert!(!looks_like_sha("zz9718fb1af618d5ce8678d0dc6e8a58f252216f"));
    }

    fn migcom(prune: Vec<String>) -> Vendor {
        Vendor {
            name: "migcom".to_string(),
            path: "Tools/mig".to_string(),
            tag: "bootstrap_cmds-138".to_string(),
            commit: "c71d2d72f48995baaea76148f61002e5299841de".to_string(),
            tree: "7ab1533c050d5104f0ad64956a03bd640464b160".to_string(),
            patches: "Manifests/mig/patches".to_string(),
            subdirs: vec!["migcom.tproj".to_string()],
            upstream: String::new(),
            license: "APSL-2.0".to_string(),
            provenance: "Manifests/mig/PROVENANCE".to_string(),
            prune,
            unused: Vec::new(),
            fetch: false,
        }
    }

    #[test]
    fn prune_list_parses() {
        let text = r#"
[[vendor]]
name    = "migcom"
path    = "Tools/mig"
tag     = "bootstrap_cmds-138"
commit  = "c71d2d72f48995baaea76148f61002e5299841de"
tree    = "7ab1533c050d5104f0ad64956a03bd640464b160"
subdirs = ["migcom.tproj"]
prune   = ["migcom.tproj/parser.c", "migcom.tproj/lexxer.c"]
"#;
        let v = parse(text).unwrap();
        assert_eq!(
            v.vendor[0].prune,
            ["migcom.tproj/parser.c", "migcom.tproj/lexxer.c"]
        );
        assert!(parse(MINIMAL).unwrap().vendor[0].prune.is_empty());
    }

    #[test]
    fn pruned_path_must_stay_absent() {
        let root = std::env::temp_dir().join(format!("forge-vendors-prune-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let dir = root.join("Tools/mig/migcom.tproj");
        std::fs::create_dir_all(&dir).unwrap();
        let rel = "migcom.tproj/parser.c".to_string();

        assert!(prune_failures(&root, &migcom(vec![rel.clone()])).is_empty());

        std::fs::write(dir.join("parser.c"), "generated").unwrap();
        let failures = prune_failures(&root, &migcom(vec![rel]));
        assert_eq!(failures.len(), 1);
        assert!(failures[0].contains("reappeared"), "{failures:?}");

        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn an_unused_name_is_a_folder_at_the_top() {
        let root =
            std::env::temp_dir().join(format!("forge-vendors-unused-{}", std::process::id()));
        std::fs::create_dir_all(root.join("K/family/Driver/Classes")).unwrap();
        std::fs::write(root.join("K/family/README"), "").unwrap();
        let entry = |name: &str| Vendor {
            path: String::from("K/family"),
            patches: String::from("K/patches"),
            unused: vec![name.to_string()],
            ..migcom(Vec::new())
        };
        assert!(unused_failures(&root, &entry("Driver")).is_empty());
        for bad in ["Drivr", "README", "Driver/Classes", "..", ".", "", "/"] {
            let failures = unused_failures(&root, &entry(bad));
            assert!(
                failures.len() == 1 && failures[0].contains("is no folder at the top"),
                "{bad}: {failures:?}"
            );
        }
        let plain = Vendor {
            patches: String::new(),
            ..entry("Driver")
        };
        assert!(unused_failures(&root, &plain)[0].contains("without 'patches'"));
        std::fs::remove_dir_all(&root).ok();
    }

    /// A fetched tree is held to its prune list too: byacc's GPL autoconf
    /// scripts must not be in build/vendor/byacc.
    #[test]
    fn a_fetched_tree_must_not_hold_a_pruned_path() {
        let (work, _) = pinned("fetched-prune", None);
        let fetched = "\n[[vendor]]\nname = \"tool\"\npath = \"build/vendor/tool\"\n\
                       upstream = \"https://example.invalid/tool\"\ntag = \"t1\"\n\
                       commit = \"ac9718fb1af618d5ce8678d0dc6e8a58f252216f\"\nlicense = \"MIT\"\n\
                       provenance = \"T/_PROVENANCE\"\nprune = [\"config.guess\"]\nfetch = true\n";
        let mut vendors = std::fs::read_to_string(work.join("VENDORS")).unwrap();
        vendors.push_str(fetched);
        std::fs::write(work.join("VENDORS"), vendors).unwrap();
        std::fs::create_dir_all(work.join("T")).unwrap();
        std::fs::write(
            work.join("T/_PROVENANCE"),
            "* Upstream URL: https://example.invalid/tool\n* Tag: t1\n\
             * Commit: ac9718fb1af618d5ce8678d0dc6e8a58f252216f\n* License: MIT\n",
        )
        .unwrap();
        check(&work).expect("no download yet");
        std::fs::create_dir_all(work.join("build/vendor/tool")).unwrap();
        std::fs::write(work.join("build/vendor/tool/main.c"), "int x;\n").unwrap();
        check(&work).expect("a download without the pruned path");
        std::fs::write(work.join("build/vendor/tool/config.guess"), "# GPL\n").unwrap();
        let err = check(&work).unwrap_err();
        assert!(
            err.contains("tool: prune path 'config.guess' reappeared"),
            "{err}"
        );
        let _ = std::fs::remove_dir_all(work.parent().unwrap());
    }

    #[test]
    fn prune_path_cannot_escape_the_vendored_tree() {
        let failures = prune_failures(Path::new("/nonexistent"), &migcom(vec!["../x".to_string()]));
        assert_eq!(failures.len(), 1);
        assert!(failures[0].contains("must stay inside"), "{failures:?}");
    }

    #[test]
    fn pin_for_answers_the_shared_cases() {
        #[derive(Deserialize)]
        struct Cases {
            vendors: String,
            case: Vec<Case>,
        }
        #[derive(Deserialize)]
        struct Case {
            source_root: String,
            pin: Option<String>,
        }
        let fixture =
            Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Tests/fixtures/vendors-pin.toml");
        let cases: Cases = toml::from_str(&std::fs::read_to_string(fixture).unwrap()).unwrap();
        let root = std::env::temp_dir().join(format!("forge-vendors-pin-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(root.join("VENDORS"), &cases.vendors).unwrap();
        for case in cases.case {
            let pin = pin_for(&root, &case.source_root).unwrap().map(|p| p.path);
            assert_eq!(pin, case.pin, "{}", case.source_root);
        }
    }

    fn run(dir: &Path, args: &[&str]) -> String {
        let out = Command::new("git")
            .args([
                "-c",
                "user.name=t",
                "-c",
                "user.email=t@t",
                "-c",
                "init.defaultBranch=main",
            ])
            .arg("-C")
            .arg(dir)
            .args(args)
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "git {args:?}: {}",
            String::from_utf8_lossy(&out.stderr)
        );
        String::from_utf8_lossy(&out.stdout).trim().to_string()
    }

    /// An upstream with tags v1 and v2 and a work tree whose VENDORS pins
    /// v1 of it at `V/up`, committed. With `sub`, the entry vendors only that
    /// upstream directory. Returns the work tree and v2's commit.
    fn pinned(label: &str, sub: Option<&str>) -> (PathBuf, String) {
        let root =
            std::env::temp_dir().join(format!("forge-vendors-{label}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let up = root.join("up");
        let work = root.join("work");
        let lib = sub.map_or(up.clone(), |s| up.join(s));
        std::fs::create_dir_all(&lib).unwrap();
        std::fs::create_dir_all(&work).unwrap();
        run(&up, &["init", "-q"]);
        std::fs::write(lib.join("a.c"), "one\n").unwrap();
        std::fs::write(lib.join("gen.c"), "bison output\n").unwrap();
        std::fs::create_dir_all(lib.join("tools")).unwrap();
        std::fs::write(lib.join("tools/t.c"), "tool\n").unwrap();
        run(&up, &["add", "."]);
        run(&up, &["commit", "-q", "-m", "one"]);
        run(&up, &["tag", "v1"]);
        std::fs::write(lib.join("a.c"), "two\n").unwrap();
        run(&up, &["commit", "-q", "-am", "two"]);
        run(&up, &["tag", "v2"]);
        let v2 = run(&up, &["rev-parse", "v2^{commit}"]);

        let prefix = sub.map_or(String::from("V/up"), |s| format!("V/up/{s}"));
        run(&work, &["init", "-q"]);
        std::fs::create_dir_all(work.join(&prefix)).unwrap();
        std::fs::write(work.join(&prefix).join("a.c"), "one\n").unwrap();
        run(&work, &["add", "."]);
        let tree = run(&work, &["write-tree", &format!("--prefix={prefix}/")]);
        let (subdirs, prune) = match sub {
            Some(s) => (
                format!("subdirs  = [\"{s}\"]\n"),
                format!("{s}/gen.c\", \"{s}/tools"),
            ),
            None => (String::new(), String::from("gen.c\", \"tools")),
        };
        let vendors = format!(
            "# pins\n[[vendor]]\nname     = \"up\"\npath     = \"V/up\"\nupstream = \"file://{}\"\n\
             tag      = \"v1\"\ncommit   = \"{}\"\ntree     = \"{tree}\"\nlicense  = \"MIT\"\n\
             provenance = \"V/_PROVENANCE\"\n{subdirs}prune    = [\"{prune}\"]\n",
            up.display(),
            "0".repeat(40)
        );
        std::fs::write(work.join("VENDORS"), vendors).unwrap();
        let record = format!(
            "* Upstream URL: file://{}\n* Tag: v1\n* Commit: {}\n* License: MIT\n",
            up.display(),
            "0".repeat(40)
        );
        std::fs::write(work.join("V/_PROVENANCE"), record).unwrap();
        run(&work, &["add", "."]);
        run(&work, &["commit", "-q", "-m", "pin"]);
        (work, v2)
    }

    /// ADR-51: a tree adopted from a local ref claims no tag and no commit, so
    /// both say `none` and the tree id is the pin; a real tag may not pair with
    /// `commit = "none"`.
    #[test]
    fn a_tree_pin_needs_no_tag_or_commit() {
        let root =
            std::env::temp_dir().join(format!("forge-vendors-treepin-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("V/up/upstream")).unwrap();
        std::fs::write(root.join("V/up/upstream/a.c"), "one\n").unwrap();
        run(&root, &["init", "-q"]);
        run(&root, &["add", "."]);
        let tree = run(&root, &["write-tree", "--prefix=V/up/upstream/"]);
        let entry = |tag: &str, commit: &str| {
            format!(
                "[[vendor]]\nname     = \"up\"\npath     = \"V/up/upstream\"\n\
                 upstream = \"https://example.invalid/up\"\ntag      = \"{tag}\"\n\
                 commit   = \"{commit}\"\ntree     = \"{tree}\"\nlicense  = \"MIT\"\n\
                 provenance = \"V/_PROVENANCE\"\nfetch    = false\n"
            )
        };
        std::fs::write(
            root.join("V/_PROVENANCE"),
            "* Upstream URL: https://example.invalid/up\n* Tag: none\n* Commit: none\n\
             * License: MIT\n",
        )
        .unwrap();
        std::fs::write(root.join("VENDORS"), entry("none", "none")).unwrap();
        run(&root, &["add", "."]);
        run(&root, &["commit", "-q", "-m", "pin"]);
        check(&root).expect("a tree id pins an entry that names no tag or commit");
        assert_eq!(
            paths(&root).unwrap(),
            vec![String::from("V/up/upstream")],
            "the gate skips the vendored tree, not the component around it"
        );

        std::fs::write(root.join("VENDORS"), entry("v1", "none")).unwrap();
        run(&root, &["add", "VENDORS"]);
        run(&root, &["commit", "-q", "-m", "tag without a commit"]);
        let err = check(&root).unwrap_err();
        assert!(
            err.contains("only tag 'none' with commit 'none' may pin by tree id"),
            "{err}"
        );
        let _ = std::fs::remove_dir_all(&root);
    }

    /// Import replaces the tree with the tag's, keeps a pruned file and a pruned
    /// directory out and
    /// stages a VENDORS entry that `forge vendors check` accepts once committed.
    #[test]
    fn import_replaces_the_tree_and_repins_it() {
        let (work, v2) = pinned("import", Some("lib"));
        std::fs::write(work.join("V/up/lib/a.c"), "local edit\n").unwrap();
        let err = import(&work, "up", "v2").unwrap_err();
        assert!(err.contains("uncommitted changes"), "{err}");
        run(&work, &["checkout", "-q", "--", "V/up/lib/a.c"]);

        import(&work, "up", "v2").expect("imports");
        assert_eq!(
            std::fs::read_to_string(work.join("V/up/lib/a.c")).unwrap(),
            "two\n"
        );
        assert!(!work.join("V/up/lib/gen.c").exists());
        assert!(!work.join("V/up/lib/tools").exists());
        let text = std::fs::read_to_string(work.join("VENDORS")).unwrap();
        assert!(text.starts_with("# pins\n"), "{text}");
        assert!(text.contains("tag      = \"v2\"\n"), "{text}");
        assert!(text.contains(&format!("commit   = \"{v2}\"\n")), "{text}");
        assert_eq!(
            run(&work, &["status", "--porcelain"]),
            "M  V/_PROVENANCE\nM  V/up/lib/a.c\nM  VENDORS"
        );
        run(&work, &["commit", "-q", "-m", "import"]);
        check(&work).expect("the new pin matches the committed tree");
        let _ = std::fs::remove_dir_all(work.parent().unwrap());
    }

    /// SYSTEM-DESIGN.md 2.1: the provenance file repeats the VENDORS pin, and
    /// a difference in any field fails the check (ADR-37).
    #[test]
    fn provenance_must_repeat_the_pin() {
        let (work, _) = pinned("provenance", None);
        check(&work).expect("the fixture's provenance matches its pin");
        let record = std::fs::read_to_string(work.join("V/_PROVENANCE")).unwrap();
        let plant = |from: &str, to: &str| {
            std::fs::write(work.join("V/_PROVENANCE"), record.replace(from, to)).unwrap();
            check(&work).unwrap_err()
        };
        let err = plant("* Tag: v1", "* Tag: v2");
        assert!(err.contains("gives Tag 'v2', VENDORS 'v1'"), "{err}");
        let err = plant("* License: MIT", "* License: BSD-3-Clause (COPYING)");
        assert!(
            err.contains("gives License 'BSD-3-Clause (COPYING)', VENDORS 'MIT'"),
            "{err}"
        );
        // The pin itself is read whole, as llvm/fetch.sh reads it; only the
        // licence and the patch directory take a note.
        let err = plant("* Tag: v1", "* Tag: v1 (or v2)");
        assert!(
            err.contains("gives Tag 'v1 (or v2)', VENDORS 'v1'"),
            "{err}"
        );
        let err = plant("* Tag: v1", "* Tag: v1\n* Tag: v2");
        assert!(err.contains("has 2 '* Tag:' lines"), "{err}");
        std::fs::write(
            work.join("V/_PROVENANCE"),
            record.replace("* License: MIT", "* License: MIT (LICENSE)"),
        )
        .unwrap();
        check(&work).expect("a note after the licence is read past");
        let err = plant("* Commit: ", "* Commit was: ");
        assert!(err.contains("has no '* Commit:' line"), "{err}");
        let err = plant(
            "* License: MIT",
            "* License: MIT\n* Local patches: V/patches",
        );
        assert!(
            err.contains("gives Local patches 'V/patches', VENDORS 'none'"),
            "{err}"
        );

        std::fs::write(work.join("V/_PROVENANCE"), &record).unwrap();
        let vendors = std::fs::read_to_string(work.join("VENDORS")).unwrap();
        std::fs::write(
            work.join("VENDORS"),
            vendors.replace("\"MIT\"", "\"LicenseRef-public-domain\""),
        )
        .unwrap();
        let err = check(&work).unwrap_err();
        assert!(
            err.contains("license 'LicenseRef-public-domain' is not accepted"),
            "{err}"
        );
        let _ = std::fs::remove_dir_all(work.parent().unwrap());
    }

    /// An entry without `subdirs` vendors the tag's whole tree.
    #[test]
    fn import_of_a_whole_upstream_tree() {
        let (work, _) = pinned("whole", None);
        import(&work, "up", "v2").expect("imports");
        assert_eq!(
            std::fs::read_to_string(work.join("V/up/a.c")).unwrap(),
            "two\n"
        );
        assert!(!work.join("V/up/gen.c").exists());
        run(&work, &["commit", "-q", "-m", "import"]);
        check(&work).expect("the new pin matches the committed tree");
        let _ = std::fs::remove_dir_all(work.parent().unwrap());
    }

    /// Nothing in the work tree changes when the tag is not a tag name or
    /// VENDORS cannot take the new pin; `--tag` reaches git inside a refspec,
    /// where `v2:refs/heads/x` would create a branch.
    #[test]
    fn import_refuses_before_it_touches_the_tree() {
        let (work, _) = pinned("refuse", Some("lib"));
        for tag in ["v2:refs/heads/hijack", "-v2", "v2..v1", ""] {
            let err = import(&work, "up", tag).unwrap_err();
            assert!(
                err.contains("E-VENDOR") && err.contains("tag"),
                "{tag}: {err}"
            );
        }
        assert_eq!(run(&work, &["branch", "--list", "hijack"]), "");

        let text = std::fs::read_to_string(work.join("VENDORS")).unwrap();
        let untreed: String = text
            .lines()
            .filter(|l| !l.starts_with("tree"))
            .map(|l| format!("{l}\n"))
            .collect();
        std::fs::write(work.join("VENDORS"), untreed).unwrap();
        run(&work, &["commit", "-q", "-am", "no tree"]);
        let err = import(&work, "up", "v2").unwrap_err();
        assert!(err.contains("lacks"), "{err}");
        assert_eq!(run(&work, &["status", "--porcelain"]), "");
        assert_eq!(
            std::fs::read_to_string(work.join("V/up/lib/a.c")).unwrap(),
            "one\n"
        );

        std::fs::write(work.join("VENDORS"), format!("{text}# edited\n")).unwrap();
        let err = import(&work, "up", "v2").unwrap_err();
        assert!(err.contains("VENDORS has uncommitted changes"), "{err}");
        let _ = std::fs::remove_dir_all(work.parent().unwrap());
    }
}
