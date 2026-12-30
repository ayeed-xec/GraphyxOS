// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge tic`: the terminfo database the image ships at /usr/share/terminfo.
//!
//! Apple's build compiles the tree's own `ncurses/misc/terminfo.src` with the
//! `tic` from ncurses/progs; ADR-17 keeps progs out of the build (GRAPHYX
//! ships no `tic` and the host gate allows no GPL tool there), so the host's
//! `tic` (ncurses-bin, the same MIT licence as the tree) does the compile.
//! `tic` writes a whole letter-per-directory tree, which a ninja edge cannot
//! name output by output, so it runs into a scratch directory and this
//! mirrors the result into the one output path ninja named: copying only
//! where the bytes changed and dropping entries the source no longer has,
//! so a rerun that writes the same bytes leaves every mtime alone.
//!
//! macOS volumes are case-insensitive, so its libncurses is built without
//! `MIXEDCASE_FILENAMES` and names a directory by the first character's code:
//! `78/xterm`, `4e/NCR260VT300WPP` beside `6e/ncr260vt300wpp`. The host's `tic`
//! writes Linux's `x/xterm`, which that library never opens, so each letter
//! directory is renamed. Alias symlinks become files first, because their
//! targets move.

use std::path::{Path, PathBuf};
use std::process::Command;

pub fn run(out: &str, src: &str) -> Result<(), String> {
    let out = PathBuf::from(out);
    let src = Path::new(src);
    let scratch = out.with_file_name(format!(
        ".{}-forge-tic-{}",
        out.file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("terminfo"),
        std::process::id()
    ));
    let _ = std::fs::remove_dir_all(&scratch);
    std::fs::create_dir_all(&scratch)
        .map_err(|e| format!("error: tic: create {}: {e}", scratch.display()))?;
    let status = Command::new("tic")
        .arg("-x")
        .arg("-o")
        .arg(&scratch)
        .arg(src)
        .status()
        .map_err(|e| format!("error: tic: run the host tic: {e}"))?;
    if !status.success() {
        return Err(format!("error: tic: the host tic exited {status}"));
    }
    name_by_code(&scratch)?;
    mirror(&scratch, &out)?;
    std::fs::remove_dir_all(&scratch)
        .map_err(|e| format!("error: tic: clean {}: {e}", scratch.display()))?;
    Ok(())
}

/// Replaces every alias symlink with a regular file holding its target's bytes,
/// then renames each directory `c` to the two hexadecimal digits of `c`, as
/// ncurses's `LEAF_FMT` has it. Two entries of one directory whose names differ
/// only by case cannot both be on the volume, so they are an error.
fn name_by_code(root: &Path) -> Result<(), String> {
    let failed = |what: &str, path: &Path, e: std::io::Error| {
        format!("error: tic: {what} {}: {e}", path.display())
    };
    let mut files = Vec::new();
    collect(root, &mut files).map_err(|e| failed("read", root, e))?;
    let mut names = std::collections::BTreeSet::new();
    for path in &files {
        let (dir, name) = match (path.parent(), path.file_name()) {
            (Some(dir), Some(name)) => (dir, name.to_string_lossy().to_lowercase()),
            _ => continue,
        };
        if !names.insert((dir.to_path_buf(), name)) {
            return Err(format!(
                "error: tic: {} differs from another entry only by case",
                path.display()
            ));
        }
        let meta = path
            .symlink_metadata()
            .map_err(|e| failed("stat", path, e))?;
        if meta.file_type().is_symlink() {
            let bytes = std::fs::read(path).map_err(|e| failed("read", path, e))?;
            std::fs::remove_file(path).map_err(|e| failed("remove", path, e))?;
            std::fs::write(path, &bytes).map_err(|e| failed("write", path, e))?;
        }
    }
    let dirs: Vec<PathBuf> = std::fs::read_dir(root)
        .and_then(|entries| entries.map(|entry| entry.map(|e| e.path())).collect())
        .map_err(|e| failed("read", root, e))?;
    for dir in dirs {
        let name = dir.file_name().unwrap_or_default().to_string_lossy();
        let &[code] = name.as_bytes() else {
            return Err(format!(
                "error: tic: {} is not a directory of one letter",
                dir.display()
            ));
        };
        std::fs::rename(&dir, root.join(format!("{code:02x}")))
            .map_err(|e| failed("rename", &dir, e))?;
    }
    Ok(())
}

fn collect(dir: &Path, files: &mut Vec<PathBuf>) -> std::io::Result<()> {
    for entry in std::fs::read_dir(dir)? {
        let path = entry?.path();
        if path.is_dir() {
            collect(&path, files)?;
        } else {
            files.push(path);
        }
    }
    Ok(())
}

/// Copies `from` over `to` entry by entry, writing only where the bytes
/// differ and removing what `from` does not have.
fn mirror(from: &Path, to: &Path) -> Result<(), String> {
    let failed = |what: &str, path: &Path, e: std::io::Error| {
        format!("error: tic: {what} {}: {e}", path.display())
    };
    if from.is_dir() {
        std::fs::create_dir_all(to).map_err(|e| failed("create", to, e))?;
        let mut entries: Vec<_> = std::fs::read_dir(from)
            .map_err(|e| failed("read", from, e))?
            .collect::<Result<_, _>>()
            .map_err(|e| failed("read", from, e))?;
        entries.sort_by_key(|entry| entry.file_name());
        for entry in &entries {
            mirror(&entry.path(), &to.join(entry.file_name()))?;
        }
        for entry in std::fs::read_dir(to).map_err(|e| failed("read", to, e))? {
            let path = entry.map_err(|e| failed("read", to, e))?.path();
            if !entries.iter().any(|e| to.join(e.file_name()) == path) {
                if path.is_dir() {
                    std::fs::remove_dir_all(&path).map_err(|e| failed("remove", &path, e))?;
                } else {
                    std::fs::remove_file(&path).map_err(|e| failed("remove", &path, e))?;
                }
            }
        }
    } else {
        let bytes = std::fs::read(from).map_err(|e| failed("read", from, e))?;
        if !std::fs::read(to).is_ok_and(|old| old == bytes) {
            std::fs::write(to, &bytes).map_err(|e| failed("write", to, e))?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{mirror, name_by_code};

    // A filesystem that folds case (macOS APFS by default) cannot hold both `N` and `n`;
    // the checks below need one, so they run where the temp directory is case-sensitive.
    fn folds_case(at: &std::path::Path) -> bool {
        let probe = at.join("forge-tic-probe");
        std::fs::create_dir_all(at).unwrap();
        std::fs::write(&probe, b"").unwrap();
        let folded = at.join("FORGE-TIC-PROBE").exists();
        std::fs::remove_file(&probe).ok();
        folded
    }

    #[test]
    fn directories_are_named_by_character_code() {
        let dir = std::env::temp_dir().join(format!("forge-tic-code-{}", std::process::id()));
        if folds_case(&dir) {
            std::fs::remove_dir_all(&dir).ok();
            return;
        }
        for name in ["N", "n", "i"] {
            std::fs::create_dir_all(dir.join(name)).unwrap();
        }
        std::fs::write(dir.join("N/NCR1"), b"entry").unwrap();
        std::os::unix::fs::symlink("../N/NCR1", dir.join("n/ncr1")).unwrap();
        std::fs::write(dir.join("i/iTerm.app"), b"other").unwrap();
        name_by_code(&dir).unwrap();
        assert_eq!(std::fs::read(dir.join("4e/NCR1")).unwrap(), b"entry");
        assert_eq!(std::fs::read(dir.join("69/iTerm.app")).unwrap(), b"other");
        let alias = dir.join("6e/ncr1");
        assert_eq!(std::fs::read(&alias).unwrap(), b"entry");
        assert!(!alias.symlink_metadata().unwrap().file_type().is_symlink());
        assert!(!dir.join("n").exists());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn names_that_differ_only_by_case_are_refused() {
        let dir = std::env::temp_dir().join(format!("forge-tic-case-{}", std::process::id()));
        if folds_case(&dir) {
            std::fs::remove_dir_all(&dir).ok();
            return;
        }
        std::fs::create_dir_all(dir.join("i")).unwrap();
        std::fs::write(dir.join("i/iterm"), b"a").unwrap();
        std::fs::write(dir.join("i/iTerm"), b"b").unwrap();
        assert!(name_by_code(&dir).unwrap_err().contains("only by case"));
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn mirror_copies_changes_and_drops_gone_entries() {
        let dir = std::env::temp_dir().join(format!("forge-tic-{}", std::process::id()));
        let (from, to) = (dir.join("from"), dir.join("to"));
        std::fs::create_dir_all(from.join("x")).unwrap();
        std::fs::create_dir_all(to.join("x")).unwrap();
        std::fs::write(to.join("x/stale"), b"old").unwrap();
        std::fs::create_dir_all(to.join("N")).unwrap();
        std::fs::write(to.join("N/NCR1"), b"old").unwrap();
        std::fs::write(from.join("x/entry"), b"data").unwrap();
        mirror(&from, &to).unwrap();
        assert_eq!(std::fs::read_to_string(to.join("x/entry")).unwrap(), "data");
        assert!(!to.join("x/stale").exists(), "a dropped entry leaves");
        assert!(!to.join("N").exists(), "a dropped directory leaves whole");
        // A second run writes nothing: the bytes are already there.
        let before = std::fs::metadata(to.join("x/entry"))
            .unwrap()
            .modified()
            .unwrap();
        std::thread::sleep(std::time::Duration::from_millis(20));
        mirror(&from, &to).unwrap();
        let after = std::fs::metadata(to.join("x/entry"))
            .unwrap()
            .modified()
            .unwrap();
        assert_eq!(before, after, "an unchanged rerun rewrote the file");
        std::fs::remove_dir_all(&dir).ok();
    }
}
