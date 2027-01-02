// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The patched build copy of a vendored tree (S01, ADR-10). A vendored tree
//! is never edited; a component whose `source_root` points into one builds
//! from `build/<target>/<name>/src/`, a copy of the pinned tree with its
//! series applied by patchseries. The series file lists, in apply order, patch
//! files or series directories whose `*.patch` files apply in name order
//! (S05).

use crate::vendors::Pin;
use std::path::{Path, PathBuf};
use std::process::Command;

/// The key a copy was made from, kept inside the copy so a finished copy
/// always carries it.
const STAMP: &str = ".copy-stamp";

/// Makes the copy at `dest` unless one made from the same pin and patches is
/// already there. A copy from other inputs is never overwritten: forge stops and
/// names it. The copy is made and patched in `<dest>.partial` and renamed into
/// place, stamp included, only once every patch applied; a failed attempt is
/// kept, at most two of them, and never deleted. The key is the pinned
/// tree id from VENDORS, not the files on disk: an uncommitted edit under the
/// vendored path does not reach the copy.
pub fn copy(tree: &Path, pin: &Pin, dest: &Path) -> Result<(), String> {
    let patchseries = find_patchseries(tree);
    copy_with(tree, pin, dest, patchseries.as_deref())
}

/// `patchseries` from PATH, else from the `forge bootstrap buildtools` output, whose
/// directory `forge` names in its own success line. Searching it here means a
/// bootstrapped tree needs no PATH edit before `forge build xnu` works.
fn find_patchseries(tree: &Path) -> Option<PathBuf> {
    on_path().or_else(|| from_build_tree(tree))
}

fn on_path() -> Option<PathBuf> {
    let path = std::env::var_os("PATH").unwrap_or_default();
    std::env::split_paths(&path)
        .map(|d| d.join("patchseries"))
        .find(|p| p.is_file())
}

/// The newest `build/toolchain/buildtools-*/bin/patchseries`.
fn from_build_tree(tree: &Path) -> Option<PathBuf> {
    let bin = crate::bootstrap::buildtools_bin(tree)?;
    let patchseries = bin.join("patchseries");
    patchseries.is_file().then_some(patchseries)
}

fn copy_with(
    tree: &Path,
    pin: &Pin,
    dest: &Path,
    patchseries: Option<&Path>,
) -> Result<(), String> {
    let patches = series(tree, pin)?;
    let mut key = format!("tree {}\n", pin.tree);
    for name in &pin.unused {
        key.push_str(&format!("without {name}\n"));
    }
    for patch in &patches {
        let bytes = std::fs::read(patch)
            .map_err(|e| format!("error: E-PATCH: read {}: {e}", patch.display()))?;
        key.push_str(&format!(
            "{:016x} {}\n",
            fnv1a(&bytes),
            display(tree, patch)
        ));
    }
    if dest.exists() {
        let old = std::fs::read_to_string(dest.join(STAMP)).unwrap_or_default();
        if old == key {
            return Ok(());
        }
        let why = if old.is_empty() {
            format!("has no {STAMP}, so forge did not make it")
        } else if old.lines().next() != key.lines().next() {
            format!(
                "was made from {}, and VENDORS now pins {}",
                old.lines().next().unwrap_or_default(),
                key.lines().next().unwrap_or_default()
            )
        } else {
            format!(
                "was made with other patches from {} or other unused folders",
                pin.patches
            )
        };
        return Err(format!(
            "error: E-STALE-COPY: {} {why}; move it aside and build again",
            dest.display()
        ));
    }
    let patchseries = match patchseries {
        Some(program) => program,
        None if patches.is_empty() => Path::new("patchseries"),
        None => return Err(String::from(
            "error: E-PATCH: patchseries is not on PATH (stage-1 build tools: forge bootstrap buildtools)",
        )),
    };
    let work = dest.with_extension("partial");
    set_aside_failed(&work)?;
    copy_used(&tree.join(&pin.path), &work, &pin.unused)?;
    for patch in &patches {
        let status = Command::new(patchseries)
            .arg("-p1")
            .arg(patch)
            .current_dir(&work)
            // What patchseries says is progress: `forge flags` prints its
            // answer on stdout, and nothing else may be there.
            .stdout(std::io::stderr())
            .status()
            .map_err(|e| format!("error: E-PATCH: cannot run patchseries: {e}"))?;
        if !status.success() {
            return Err(format!(
                "error: E-PATCH: {} does not apply to {} ({status}); the partly patched copy is {}",
                display(tree, patch),
                pin.path,
                work.display()
            ));
        }
    }
    let stamp = work.join(STAMP);
    std::fs::write(&stamp, key).map_err(|e| format!("error: write {}: {e}", stamp.display()))?;
    std::fs::rename(&work, dest)
        .map_err(|e| format!("error: move {} to {}: {e}", work.display(), dest.display()))
}

/// Keeps a failed attempt for inspection: a `<dest>.partial` left by the
/// previous run becomes `<dest>.failed`. When a `.failed` copy is already
/// there, forge stops rather than delete it (AGENTS.md: build commands never
/// delete); removing old copies is the user's call. So failed runs hold at
/// most two copies.
fn set_aside_failed(work: &Path) -> Result<(), String> {
    if !work.exists() {
        return Ok(());
    }
    let failed = work.with_extension("failed");
    if failed.exists() {
        return Err(format!(
            "error: E-PATCH: {} and {} are copies left by two failed runs; \
             remove or move {} and build again",
            work.display(),
            failed.display(),
            failed.display()
        ));
    }
    std::fs::rename(work, &failed).map_err(|e| {
        format!(
            "error: move {} to {}: {e}",
            work.display(),
            failed.display()
        )
    })
}

/// The patch files the series names, in apply order.
fn series(tree: &Path, pin: &Pin) -> Result<Vec<PathBuf>, String> {
    let dir = tree.join(&pin.patches);
    let list = dir.join("series");
    let text = std::fs::read_to_string(&list)
        .map_err(|e| format!("error: E-PATCH: read {}: {e}", list.display()))?;
    let mut patches = Vec::new();
    for entry in text.lines().map(str::trim) {
        if entry.is_empty() || entry.starts_with('#') {
            continue;
        }
        let path = dir.join(entry);
        if path.is_dir() {
            let mut files: Vec<PathBuf> = std::fs::read_dir(&path)
                .map_err(|e| format!("error: E-PATCH: read {}: {e}", path.display()))?
                .flatten()
                .map(|e| e.path())
                .filter(|p| p.extension().is_some_and(|x| x == "patch"))
                .collect();
            files.sort();
            patches.extend(files);
        } else if path.is_file() {
            patches.push(path);
        } else {
            return Err(format!(
                "error: E-PATCH: {} names {entry}, which does not exist",
                list.display()
            ));
        }
    }
    Ok(patches)
}

fn copy_tree(from: &Path, to: &Path) -> Result<(), String> {
    copy_used(from, to, &[])
}

/// Copies a tree without the entries at its top that `unused` names. A name that
/// is not there is an error: a list that has gone wrong leaves nothing out.
fn copy_used(from: &Path, to: &Path, unused: &[String]) -> Result<(), String> {
    if let Some(name) = unused
        .iter()
        .find(|name| !crate::vendors::is_folder_at_the_top(from, name))
    {
        return Err(format!(
            "error: VENDORS: unused '{name}' is no folder in {}",
            from.display()
        ));
    }
    let fail = |p: &Path, e: std::io::Error| format!("error: copy {}: {e}", p.display());
    std::fs::create_dir_all(to).map_err(|e| fail(to, e))?;
    for entry in std::fs::read_dir(from)
        .map_err(|e| fail(from, e))?
        .flatten()
    {
        if unused.iter().any(|name| entry.file_name() == name.as_str()) {
            continue;
        }
        let src = entry.path();
        let dst = to.join(entry.file_name());
        let kind = entry.file_type().map_err(|e| fail(&src, e))?;
        if kind.is_symlink() {
            let link = std::fs::read_link(&src).map_err(|e| fail(&src, e))?;
            std::os::unix::fs::symlink(link, &dst).map_err(|e| fail(&dst, e))?;
        } else if kind.is_dir() {
            copy_tree(&src, &dst)?;
        } else {
            std::fs::copy(&src, &dst).map_err(|e| fail(&src, e))?;
        }
    }
    Ok(())
}

/// FNV-1a: enough to tell one patch text from another in the stamp.
fn fnv1a(bytes: &[u8]) -> u64 {
    bytes.iter().fold(0xcbf2_9ce4_8422_2325, |h, b| {
        (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3)
    })
}

fn display(tree: &Path, path: &Path) -> String {
    path.strip_prefix(tree)
        .unwrap_or(path)
        .display()
        .to_string()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    /// A series directory applies its patches in name order, and a second
    /// build reuses the copy instead of patching it twice.
    #[test]
    fn series_directories_apply_in_name_order() {
        let root = std::env::temp_dir().join(format!("forge-patch-{}", std::process::id()));
        fs::create_dir_all(root.join("K/patches/two")).unwrap();
        fs::write(root.join("K/patches/series"), "# order\none.patch\ntwo\n").unwrap();
        fs::write(root.join("K/patches/one.patch"), "").unwrap();
        fs::write(root.join("K/patches/two/0002-b.patch"), "").unwrap();
        fs::write(root.join("K/patches/two/0001-a.patch"), "").unwrap();
        fs::write(root.join("K/patches/two/README"), "").unwrap();
        let pin = Pin {
            path: String::from("K/xnu"),
            tree: String::from("t"),
            patches: String::from("K/patches"),
            unused: Vec::new(),
        };
        let names: Vec<String> = series(&root, &pin)
            .unwrap()
            .iter()
            .map(|p| display(&root, p))
            .collect();
        assert_eq!(
            names,
            [
                "K/patches/one.patch",
                "K/patches/two/0001-a.patch",
                "K/patches/two/0002-b.patch"
            ]
        );
        fs::write(root.join("K/patches/series"), "three\n").unwrap();
        assert!(series(&root, &pin).unwrap_err().contains("names three"));
        fs::remove_dir_all(&root).ok();
    }

    #[test]
    fn a_copy_from_other_inputs_is_not_overwritten() {
        let root = std::env::temp_dir().join(format!("forge-patch-stale-{}", std::process::id()));
        fs::create_dir_all(root.join("K/patches")).unwrap();
        fs::create_dir_all(root.join("K/xnu")).unwrap();
        fs::write(root.join("K/xnu/a.c"), "a\n").unwrap();
        fs::write(root.join("K/patches/series"), "").unwrap();
        let mut pin = Pin {
            path: String::from("K/xnu"),
            tree: String::from("t1"),
            patches: String::from("K/patches"),
            unused: Vec::new(),
        };
        let dest = root.join("build/src");
        copy(&root, &pin, &dest).unwrap();
        assert_eq!(fs::read_to_string(dest.join("a.c")).unwrap(), "a\n");
        assert!(dest.join(STAMP).is_file(), "the copy carries its stamp");
        copy(&root, &pin, &dest).expect("same inputs reuse the copy");
        pin.tree = String::from("t2");
        let err = copy(&root, &pin, &dest).unwrap_err();
        assert!(
            err.contains("E-STALE-COPY")
                && err.contains("made from tree t1, and VENDORS now pins tree t2"),
            "{err}"
        );
        fs::remove_dir_all(&root).ok();
    }

    /// What VENDORS names as unused does not get into a copy, and a name that
    /// is not in the tree is refused.
    #[test]
    fn an_unused_folder_is_not_copied() {
        let root = std::env::temp_dir().join(format!("forge-patch-unused-{}", std::process::id()));
        fs::create_dir_all(root.join("K/patches")).unwrap();
        fs::create_dir_all(root.join("K/family/used/other")).unwrap();
        fs::create_dir_all(root.join("K/family/other")).unwrap();
        fs::write(root.join("K/family/other/a.c"), "a\n").unwrap();
        fs::write(root.join("K/family/used/other/b.c"), "b\n").unwrap();
        fs::write(root.join("K/patches/series"), "").unwrap();
        let mut pin = Pin {
            path: String::from("K/family"),
            tree: String::from("t"),
            patches: String::from("K/patches"),
            unused: vec![String::from("other")],
        };
        copy(&root, &pin, &root.join("build/src")).unwrap();
        assert!(!root.join("build/src/other").exists());
        assert!(
            root.join("build/src/used/other/b.c").is_file(),
            "only at the top"
        );
        for bad in ["", ".", "..", "other/", "./other", "used/other", "/"] {
            pin.unused = vec![String::from(bad)];
            let err = copy(&root, &pin, &root.join("build/new")).unwrap_err();
            assert!(err.contains("is no folder"), "{bad}: {err}");
        }
        pin.unused = vec![String::from("othr")];
        let err = copy(&root, &pin, &root.join("build/src")).unwrap_err();
        assert!(err.contains("E-STALE-COPY"), "{err}");
        let err = copy(&root, &pin, &root.join("build/new")).unwrap_err();
        assert!(err.contains("unused 'othr' is no folder"), "{err}");
        fs::remove_dir_all(&root).ok();
    }

    /// A patch that does not apply leaves nothing at the copy's place, so
    /// the next build fails on the patch again instead of calling a partial
    /// copy stale, and repeated failures do not pile up copies.
    #[test]
    fn a_failed_patch_leaves_no_copy() {
        let root = std::env::temp_dir().join(format!("forge-patch-fail-{}", std::process::id()));
        fs::create_dir_all(root.join("K/patches")).unwrap();
        fs::create_dir_all(root.join("K/xnu")).unwrap();
        fs::write(root.join("K/xnu/a.c"), "a\n").unwrap();
        fs::write(root.join("K/patches/series"), "bad.patch\n").unwrap();
        fs::write(
            root.join("K/patches/bad.patch"),
            "--- a/a.c\n+++ b/a.c\n@@ -1 +1 @@\n-not a\n+b\n",
        )
        .unwrap();
        let pin = Pin {
            path: String::from("K/xnu"),
            tree: String::from("t"),
            patches: String::from("K/patches"),
            unused: Vec::new(),
        };
        let dest = root.join("build/src");
        let err = copy_with(&root, &pin, &dest, None).unwrap_err();
        assert!(err.contains("patchseries is not on PATH"), "{err}");
        assert!(
            !root.join("build").exists(),
            "copied before finding patchseries"
        );

        // A patchseries that marks the copy it ran in, then fails.
        let patchseries = root.join("patchseries");
        fs::write(&patchseries, "#!/bin/sh\necho ran >>mark\nexit 1\n").unwrap();
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(&patchseries, fs::Permissions::from_mode(0o755)).unwrap();
        for _ in 0..2 {
            let err = copy_with(&root, &pin, &dest, Some(&patchseries)).unwrap_err();
            assert!(err.contains("does not apply"), "{err}");
            assert!(!dest.exists(), "{err}");
        }
        // The third run would have to replace the failed copy kept from the
        // first; forge leaves that to the user and deletes nothing.
        let err = copy_with(&root, &pin, &dest, Some(&patchseries)).unwrap_err();
        let partial = root.join("build/src.partial");
        let failed = root.join("build/src.failed");
        assert!(
            err.contains("remove or move") && err.contains(&failed.display().to_string()),
            "{err}"
        );
        for copy in [&partial, &failed] {
            assert_eq!(fs::read_to_string(copy.join("mark")).unwrap(), "ran\n");
        }
        assert_eq!(fs::read_dir(root.join("build")).unwrap().count(), 2);
        fs::remove_dir_all(&root).ok();
    }

    /// After `forge bootstrap buildtools`, `forge` finds patchseries in the tree it
    /// built them in, so `forge build xnu` works with no PATH edit; a tree that
    /// never bootstrapped reports none rather than guessing.
    #[test]
    fn patchseries_comes_from_the_bootstrapped_toolchain() {
        let root = std::env::temp_dir().join(format!("forge-patch-tree-{}", std::process::id()));
        let bin = root
            .join("build/toolchain")
            .join("buildtools-t1")
            .join("bin");
        assert_eq!(from_build_tree(&root), None);
        fs::create_dir_all(&bin).unwrap();
        fs::write(bin.join("patchseries"), "").unwrap();
        assert_eq!(from_build_tree(&root), Some(bin.join("patchseries")));
        fs::remove_dir_all(&root).ok();
    }
}
