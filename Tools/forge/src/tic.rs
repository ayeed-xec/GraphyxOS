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
//! The image volume is case-insensitive, while ncurses's source holds 22
//! entries whose names differ only by case (`N/NCR260VT300WPP` beside
//! `n/ncr260vt300wpp`, `P/P4` beside `p/p4`, `E/Eterm` beside `e/eterm`,
//! `L/LFT-PC850` beside `l/lft-pc850`). Alias symlinks are copied as files
//! first, so `i/iterm` and `n/ncr260vt300wpp` outlive the uppercase entries they
//! point at, and only all-lowercase names are kept: the letter directories
//! (`x/xterm`, `x/xterm-256color`, `v/vt100`, `d/dumb`) that TERM names on
//! macOS and in the tests look up.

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
    prune_uppercase(&scratch)?;
    mirror(&scratch, &out)?;
    std::fs::remove_dir_all(&scratch)
        .map_err(|e| format!("error: tic: clean {}: {e}", scratch.display()))?;
    Ok(())
}

/// Replaces every alias symlink with a regular file holding its target's bytes,
/// removes every entry whose path is not all lowercase (the 22 uppercase legacy
/// names), then removes directories left empty. Materialising first keeps
/// aliases such as `i/iterm -> iTerm.app` and
/// `n/ncr260vt300wpp -> ../N/NCR260VT300WPP` after their targets are dropped.
fn prune_uppercase(root: &Path) -> Result<(), String> {
    let failed = |what: &str, path: &Path, e: std::io::Error| {
        format!("error: tic: {what} {}: {e}", path.display())
    };
    let mut files = Vec::new();
    collect(root, &mut files).map_err(|e| format!("error: tic: read {}: {e}", root.display()))?;
    for path in &files {
        let meta = path
            .symlink_metadata()
            .map_err(|e| failed("stat", path, e))?;
        if meta.file_type().is_symlink() {
            let target = std::fs::canonicalize(path).map_err(|e| failed("resolve", path, e))?;
            let bytes = std::fs::read(&target).map_err(|e| failed("read", &target, e))?;
            std::fs::remove_file(path).map_err(|e| failed("remove", path, e))?;
            std::fs::write(path, &bytes).map_err(|e| failed("write", path, e))?;
        }
    }
    for path in files {
        let rel = path.strip_prefix(root).unwrap_or(&path).to_string_lossy();
        if rel != rel.to_lowercase() {
            std::fs::remove_file(&path).map_err(|e| failed("remove", &path, e))?;
        }
    }
    prune_empty_dirs(root, root).map_err(|e| format!("error: tic: prune {}: {e}", root.display()))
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

fn prune_empty_dirs(root: &Path, dir: &Path) -> std::io::Result<()> {
    for entry in std::fs::read_dir(dir)? {
        let path = entry?.path();
        if path.is_dir() {
            prune_empty_dirs(root, &path)?;
        }
    }
    if dir != root && std::fs::read_dir(dir)?.next().is_none() {
        std::fs::remove_dir(dir)?;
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
    use super::{mirror, prune_uppercase};

    #[test]
    fn prune_drops_uppercase_names_and_their_directories() {
        let dir = std::env::temp_dir().join(format!("forge-tic-case-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("N")).unwrap();
        std::fs::create_dir_all(dir.join("i")).unwrap();
        std::fs::create_dir_all(dir.join("P")).unwrap();
        std::fs::write(dir.join("N/NCR1"), b"upper").unwrap();
        std::fs::write(dir.join("i/iTerm.app"), b"alias target").unwrap();
        std::os::unix::fs::symlink("iTerm.app", dir.join("i/iterm")).unwrap();
        std::fs::write(dir.join("P/P4"), b"upper").unwrap();
        std::fs::write(dir.join("i/other"), b"x").unwrap();
        prune_uppercase(&dir).unwrap();
        assert_eq!(std::fs::read(dir.join("i/iterm")).unwrap(), b"alias target");
        assert!(!dir
            .join("i/iterm")
            .symlink_metadata()
            .unwrap()
            .file_type()
            .is_symlink());
        assert!(!dir.join("i/iTerm.app").exists());
        assert!(dir.join("i/other").exists());
        assert!(!dir.join("N").exists(), "the uppercase directory goes");
        assert!(!dir.join("P").exists(), "so does a lone uppercase one");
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
