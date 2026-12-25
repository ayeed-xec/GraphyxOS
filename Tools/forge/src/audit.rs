// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use crate::manifest::Manifest;
use std::collections::BTreeMap;
use std::path::Path;
use std::process::Command;

/// The one licence policy lives in `license.rs`; the manifest check asks the
/// same judge a source header goes through, so the two cannot drift (GAP-56).
fn verdict(license: &str) -> Result<(), &'static str> {
    match crate::license::verdict(license.trim()) {
        Ok(()) => Ok(()),
        Err(id) if crate::license::prohibited(&id) => Err("is prohibited"),
        Err(_) => Err("is not on the accept list"),
    }
}

/// Each manifest whose `license` the policy refuses. Every command checks
/// these before it reads the graph (S01); the audit adds the tree's files.
pub fn manifest_licenses(manifests: &BTreeMap<String, Manifest>) -> Vec<String> {
    manifests
        .values()
        .filter_map(|m| {
            let why = verdict(&m.license).err()?;
            Some(format!(
                "{}: manifest license '{}' {why}",
                m.name, m.license
            ))
        })
        .collect()
}

pub fn license(tree: &Path, manifests: &BTreeMap<String, Manifest>) -> Result<(), String> {
    let mut failures = manifest_licenses(manifests);
    let vendored = crate::vendors::paths(tree).map_err(|e| format!("error: license audit: {e}"))?;
    let exempt = Exempt::read(tree).map_err(|e| format!("error: license audit: {e}"))?;
    let mut used = vec![false; exempt.entries.len()];
    for rel in tracked(tree).map_err(|e| format!("error: license audit: {e}"))? {
        if is_vendored(&rel, &vendored) {
            continue;
        }
        let exempt_at = exempt.covering(&rel);
        if let Some(i) = exempt_at {
            used[i] = true;
        }
        if let Err(why) = crate::license::judge_owned(&tree.join(&rel), exempt_at.is_some()) {
            failures.push(format!("{rel}: {why}"));
        }
    }
    for (entry, used) in exempt.entries.iter().zip(used) {
        if !used {
            failures.push(format!(
                "{EXEMPT_TXT} exempts {entry}, which is not a tracked file"
            ));
        }
    }
    if failures.is_empty() {
        return Ok(());
    }
    let mut lines: Vec<String> = failures
        .iter()
        .map(|f| format!("error: license audit: {f}"))
        .collect();
    lines.push(format!(
        "       (Docs/design/05-build-system.md license audit gate; accepted: {})",
        crate::license::allowed_ids().join(", ")
    ));
    Err(lines.join("\n"))
}

/// Every file we own carries its SPDX header (SYSTEM-DESIGN.md 2.1): every
/// tracked file outside the trees `VENDORS` pins, judged by
/// `license::judge_owned`. `Tools/ci/check-spdx.sh` reads the same exemption
/// list and applies the same rule, so the gate and the audit judge the same
/// files the same way (ADR-37).
const EXEMPT_TXT: &str = "Tools/ci/spdx-exempt.txt";

/// The tracked files of the tree, relative to it. A tree outside any git work
/// tree (a `forge --root` fixture) tracks nothing; inside one, git must answer,
/// or a refusal such as an unsafe directory would read as a clean tree.
fn tracked(tree: &Path) -> Result<Vec<String>, String> {
    let root = std::fs::canonicalize(tree).unwrap_or_else(|_| tree.to_path_buf());
    if !root.ancestors().any(|d| d.join(".git").exists()) {
        return Ok(Vec::new());
    }
    let out = Command::new("git")
        .arg("-C")
        .arg(tree)
        .args(["ls-files", "-z"])
        .output()
        .map_err(|e| format!("cannot run git ls-files: {e}"))?;
    if !out.status.success() {
        return Err(format!(
            "git ls-files failed: {}",
            String::from_utf8_lossy(&out.stderr).trim()
        ));
    }
    Ok(String::from_utf8_lossy(&out.stdout)
        .split('\0')
        .filter(|p| !p.is_empty())
        .map(str::to_string)
        .collect())
}

fn is_vendored(rel: &str, vendored: &[String]) -> bool {
    vendored
        .iter()
        .any(|v| rel == v || rel.starts_with(&format!("{v}/")))
}

/// `Tools/ci/spdx-exempt.txt`: one tracked file per line that may go without
/// an SPDX header. A tree without the list exempts nothing.
struct Exempt {
    entries: Vec<String>,
}

impl Exempt {
    fn read(tree: &Path) -> Result<Self, String> {
        match std::fs::read_to_string(tree.join(EXEMPT_TXT)) {
            Ok(text) => Self::parse(&text),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Self {
                entries: Vec::new(),
            }),
            Err(e) => Err(format!("cannot read {EXEMPT_TXT}: {e}")),
        }
    }

    /// Read as check-spdx.sh reads it: a line is blank, a comment starting in
    /// column one, or a tree-relative path with no empty, `.` or `..`
    /// component and no whitespace. Anything else is an error.
    fn parse(text: &str) -> Result<Self, String> {
        let mut entries = Vec::new();
        for (n, line) in text.split('\n').enumerate() {
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let bad = line.contains(crate::license::is_space)
                || line
                    .split('/')
                    .any(|c| c.is_empty() || c == "." || c == "..");
            if bad {
                return Err(format!(
                    "{EXEMPT_TXT}:{}: not a tree-relative path: {line}",
                    n + 1
                ));
            }
            entries.push(line.to_string());
        }
        Ok(Self { entries })
    }

    fn covering(&self, rel: &str) -> Option<usize> {
        self.entries.iter().position(|e| e == rel)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn copyleft_ids_are_refused_by_exact_id() {
        for id in [
            "GPL-2.0-only",
            "LGPL-2.1-or-later",
            "AGPL-3.0",
            "gpl-3.0",
            "GPL-2.0+",
        ] {
            assert_eq!(verdict(id), Err("is prohibited"), "{id} must be refused");
        }
    }

    /// GAP-56: a copyleft branch refuses the expression whatever the operator,
    /// and the message says so instead of blaming a permissive id.
    #[test]
    fn copyleft_under_or_is_refused_as_prohibited() {
        assert_eq!(verdict("Apache-2.0 OR GPL-2.0"), Err("is prohibited"));
    }

    /// SYSTEM-DESIGN.md 2.1 lists neither `Unlicense` nor a bare `BSD`, so a
    /// manifest holding either is refused; the SPDX clause ids are the names.
    #[test]
    fn lookalike_ids_are_not_accepted() {
        for id in ["BSD", "MIT-0", "Unlicense"] {
            assert_eq!(verdict(id), Err("is not on the accept list"), "{id}");
        }
    }

    /// ADR-24 lists BSD-4-Clause, so the audit must not refuse what the gates
    /// allow: the two used to disagree (the audit kept its own shorter list).
    /// The component licences SYSTEM-DESIGN.md 2.1 adds to the plain permissive
    /// ones must stay accepted: forge and the shell gates read one policy file, so
    /// this is a guard on that file, not a comparison of two copies.
    #[test]
    fn component_licences_stay_accepted() {
        for id in ["BSD-4-Clause", "APSL-1.2", "Unicode-3.0", "OpenSSL"] {
            assert!(verdict(id).is_ok(), "{id} is on the ADR-24 list");
        }
        assert!(verdict("MIT OR Apache-2.0").is_ok());
        assert!(verdict("MIT AND GPL-2.0-only").is_err());
    }

    #[test]
    fn exempt_list_is_read_as_the_gate_reads_it() {
        let list = Exempt::parse("# why\n\nLICENSE\nTools/mig/tests/golden/trivial.h\n").unwrap();
        assert_eq!(list.covering("LICENSE"), Some(0));
        assert_eq!(list.covering("Tools/mig/tests/golden/trivial.h"), Some(1));
        assert_eq!(list.covering("Tools/mig/tests/golden/new.c"), None);
        assert_eq!(list.covering("Libraries/libhello/LICENSE"), None);
        for line in [
            " LICENSE",
            "a b",
            "/LICENSE",
            "a//b",
            "a/./b",
            "../b",
            "a/../b",
            "/",
            "Tools/mig/tests/golden/",
        ] {
            assert!(Exempt::parse(line).is_err(), "{line:?} must be refused");
        }
    }

    /// The cases Tests/gates/planted.sh plants in check-spdx.sh, so the gate
    /// and the audit are held to the same files and the same reading.
    #[test]
    fn every_tracked_file_we_own_is_judged() {
        // A new directory each run: git init in a leftover one would see its
        // old files, and nothing here deletes one (AGENTS.md).
        let nanos = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let root =
            std::env::temp_dir().join(format!("forge-audit-own-{}-{nanos}", std::process::id()));
        std::fs::create_dir_all(root.join("V")).unwrap();
        std::fs::create_dir_all(root.join("Tools/ci")).unwrap();
        let write = |rel: &str, text: &str| std::fs::write(root.join(rel), text).unwrap();
        let git = |args: &[&str]| {
            let ok = Command::new("git")
                .args(["-c", "user.name=t", "-c", "user.email=t@t", "-C"])
                .arg(&root)
                .args(args)
                .status()
                .unwrap()
                .success();
            assert!(ok, "git {args:?}");
        };
        let licensed = "// SPDX-License-Identifier: BSD-2-Clause\n";
        write(
            "VENDORS",
            "# SPDX-License-Identifier: BSD-2-Clause\n[[vendor]]\nname = \"v\"\npath = \"V\"\n",
        );
        write("V/upstream.c", "int upstream;\n");
        write(
            EXEMPT_TXT,
            "# SPDX-License-Identifier: BSD-2-Clause\nLICENSE\ngone.txt\nhelper.sh\nCOPYING\n",
        );
        write("LICENSE", "BSD 2-Clause License\n");
        write(
            "helper.sh",
            "#!/bin/sh\n# SPDX-License-Identifier: GPL-2.0-only\n",
        );
        write("COPYING", "Preamble\n\n    GNU GENERAL PUBLIC LICENSE\n");
        write("doc.md", "# Doc\n");
        write("start.S", "\t.text\n");
        write("kernel.ld", "ENTRY(_start)\n");
        write("late.c", &format!("\n\n{licensed}"));
        write("nul.c", &format!("{licensed}\0int x;\n"));
        write("long.c", &format!("// {}\n{licensed}", "x".repeat(8192)));
        write(
            "gpl.svg",
            "<!-- SPDX-License-Identifier: GPL-2.0-only -->\n<svg/>\n",
        );
        git(&["init", "-q"]);
        git(&["add", "."]);
        write("untracked.md", "# not added\n");

        let err = license(&root, &BTreeMap::new()).unwrap_err();
        for named in [
            "doc.md: no SPDX",
            "start.S: no SPDX",
            "kernel.ld: no SPDX",
            "late.c: no SPDX",
            "gpl.svg: SPDX 'GPL-2.0-only' is prohibited",
            "helper.sh: SPDX 'GPL-2.0-only' is prohibited",
            "COPYING: licence text names GPL",
            "nul.c: a NUL byte",
            "long.c: the first 2 lines run past 8192 bytes",
            "exempts gone.txt",
        ] {
            assert!(err.contains(named), "{named} not reported:\n{err}");
        }
        for skipped in [
            "V/upstream.c",
            "LICENSE",
            "untracked.md",
            "VENDORS",
            EXEMPT_TXT,
        ] {
            assert!(
                !err.contains(&format!("{skipped}:")),
                "{skipped} reported:\n{err}"
            );
        }

        write(
            EXEMPT_TXT,
            "# SPDX-License-Identifier: BSD-2-Clause\nLICENSE\n",
        );
        for rel in [
            "doc.md",
            "gpl.svg",
            "start.S",
            "kernel.ld",
            "late.c",
            "nul.c",
            "long.c",
            "helper.sh",
            "COPYING",
        ] {
            write(rel, licensed);
        }
        license(&root, &BTreeMap::new()).expect("every owned file is licensed");
    }

    #[test]
    fn accept_list_matches_case_insensitively() {
        for id in ["BSD-2-Clause", "bsd-3-clause", "0BSD", "ISC", "OPENSSL"] {
            assert!(verdict(id).is_ok(), "{id} must be accepted");
        }
    }
}
