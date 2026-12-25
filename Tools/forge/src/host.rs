// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Host tools that forge does not compile through ninja (S01, S02): Rust tools,
//! `kind = "host-tool"` with `cargo = "Cargo.toml"`, built for target `host`
//! with `cargo build --locked --release`; and stage-1 tools whose `recipe`
//! script builds them (ADR-36).

use crate::manifest::Manifest;
use std::collections::BTreeSet;
use std::path::{Path, PathBuf};
use std::process::Command;

/// Builds the tool, whose binary is named after the component.
/// The cargo target directory is `build/host/<name>/cargo/`, so a build never
/// writes into the crate's own `target/`. cargo runs from the tree root, so
/// the tree's `.cargo/config.toml` and `rust-toolchain.toml` apply.
pub fn cargo_build(tree: &Path, m: &Manifest) -> Result<(), String> {
    let manifest_path = tree.join(&m.dir).join(&m.cargo);
    let target_dir = target_dir(tree, m);
    let status = Command::new("cargo")
        .current_dir(tree)
        .args(["build", "--locked", "--release", "--manifest-path"])
        .arg(&manifest_path)
        .arg("--target-dir")
        .arg(&target_dir)
        .status()
        .map_err(|e| format!("error: {}: cannot run cargo: {e}", m.name))?;
    if !status.success() {
        return Err(format!(
            "error: {}: cargo build of {} failed with {status}",
            m.name,
            manifest_path.display()
        ));
    }
    let binary = binary(tree, m);
    if !binary.is_file() {
        return Err(format!(
            "error: {}: cargo built no binary named {} (a host tool's binary is named after its component)",
            m.name,
            binary.display()
        ));
    }
    Ok(())
}

fn target_dir(tree: &Path, m: &Manifest) -> PathBuf {
    tree.join("build").join("host").join(&m.name).join("cargo")
}

/// Where `cargo_build` leaves the tool.
pub fn binary(tree: &Path, m: &Manifest) -> PathBuf {
    target_dir(tree, m).join("release").join(&m.name)
}

/// Runs each distinct recipe once, as `bash <recipe>` from the tree root, the
/// way `forge bootstrap` runs it: byacc and unifdef share one recipe, which
/// builds both. A recipe caches its output under its own key, so a second run
/// is a cache hit.
pub fn recipe_build<'a>(
    tree: &Path,
    tools: impl Iterator<Item = &'a Manifest>,
) -> Result<(), String> {
    let mut seen = BTreeSet::new();
    for m in tools {
        if !seen.insert(m.recipe.as_str()) {
            continue;
        }
        let script = tree.join(&m.recipe);
        if !script.is_file() {
            return Err(format!(
                "error: {}: recipe {} does not exist",
                m.name,
                script.display()
            ));
        }
        let status = Command::new("bash")
            .arg(&script)
            .current_dir(tree)
            .status()
            .map_err(|e| format!("error: {}: cannot run bash: {e}", m.name))?;
        if !status.success() {
            return Err(format!(
                "error: {}: recipe {} failed with {status}",
                m.name, m.recipe
            ));
        }
    }
    Ok(())
}
