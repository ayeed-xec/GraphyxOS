// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! A component of kind `libraries` (ADR-565): its recipe, a script, builds libraries for a
//! target with a build system of its own. The manifest names every file the recipe installs, by
//! its path from the root of the volume: `libraries` has the dylibs, each with that path as its
//! install name, and `installs` the rest. `$arch` in a name is the target's architecture.
//!
//! ninja runs `forge recipe` when the script, a path of `recipe_inputs`, or anything that the
//! component's dependencies stage has changed. Each run gets a new directory,
//! `build/<target>/<name>/runs/<n>`, with an SDK in `sdk` that holds what those dependencies
//! stage and nothing else, and an empty `root` for the files.

use crate::flags::{Target, SYSROOT};
use crate::macho;
use crate::manifest::Manifest;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::process::Command;

pub const KIND: &str = "libraries";

/// The libraries that the recipe installs, relative to the root of the volume.
pub fn libraries(m: &Manifest, target: &Target) -> Vec<String> {
    named(&m.libraries, target)
}

/// Every file that the recipe installs, the libraries first.
pub fn files(m: &Manifest, target: &Target) -> Vec<String> {
    let mut all = named(&m.libraries, target);
    all.extend(named(&m.installs, target));
    all
}

fn named(list: &[String], target: &Target) -> Vec<String> {
    list.iter()
        .map(|file| file.replace("$arch", target.arch))
        .collect()
}

/// Where a file is kept, relative to `build/<target>/`.
pub fn output(m: &Manifest, file: &str) -> String {
    format!("{}/root/{file}", m.name)
}

/// The component and everything it depends on.
pub fn closure<'a>(
    m: &'a Manifest,
    manifests: &'a BTreeMap<String, Manifest>,
) -> BTreeSet<&'a str> {
    let mut seen = BTreeSet::new();
    let mut queue: Vec<&str> = m.deps.internal.iter().map(String::as_str).collect();
    while let Some(name) = queue.pop() {
        if seen.insert(name) {
            queue.extend(manifests[name].deps.internal.iter().map(String::as_str));
        }
    }
    seen
}

/// What the manifest of a `libraries` component has to say, and what only it may say.
pub fn check_schema(m: &Manifest) -> Result<(), String> {
    let own = [
        ("libraries", m.libraries.is_empty()),
        ("installs", m.installs.is_empty()),
        ("recipe_inputs", m.recipe_inputs.is_empty()),
    ];
    if m.kind != KIND {
        return match own.iter().find(|(_, empty)| !empty) {
            Some((key, _)) => Err(format!(
                "E-SCHEMA: component '{}' sets {key}, but kind is '{}'; only kind '{KIND}' has it",
                m.name, m.kind
            )),
            None => Ok(()),
        };
    }
    if m.recipe.is_empty() || m.libraries.is_empty() {
        return Err(format!(
            "E-SCHEMA: component '{}' of kind '{KIND}' needs a recipe and the libraries it installs",
            m.name
        ));
    }
    if m.targets.is_empty() || !m.deps.upward.is_empty() {
        return Err(format!(
            "E-SCHEMA: component '{}' of kind '{KIND}' names its targets and has no upward dependency",
            m.name
        ));
    }
    let mut seen = BTreeSet::new();
    for file in m.libraries.iter().chain(&m.installs) {
        let plain = file
            .split('/')
            .all(|part| !matches!(part, "" | "." | "..") && !part.chars().any(char::is_control));
        if !plain || file.replace("$arch", "").contains('$') {
            return Err(format!(
                "E-SCHEMA: component '{}' installs '{file}', which is no path from the root of a volume",
                m.name
            ));
        }
        if !seen.insert(file) {
            return Err(format!(
                "E-SCHEMA: component '{}' names '{file}' twice",
                m.name
            ));
        }
    }
    Ok(())
}

/// Runs the recipe of `m` and keeps what it made. `sdk` fills a directory with what the
/// dependencies stage; `keep` copies a file, and leaves one with the same bytes alone.
pub fn run(
    tree: &Path,
    build: &Path,
    m: &Manifest,
    target: &Target,
    sdk: impl Fn(&Path, &Path) -> Result<(), String>,
    keep: impl Fn(&Path, &Path) -> Result<(), String>,
) -> Result<(), String> {
    let script = tree.join(&m.recipe);
    if !script.is_file() {
        return Err(format!(
            "error: E-RECIPE: {}: {} does not exist",
            m.name,
            script.display()
        ));
    }
    let dir = new_run(&build.join(&m.name).join("runs"))?;
    let (sysroot, root) = (dir.join("sdk"), dir.join("root"));
    for made in [&sysroot, &root] {
        std::fs::create_dir(made).map_err(|e| format!("error: create {}: {e}", made.display()))?;
    }
    sdk(&build.join(SYSROOT), &sysroot)?;
    let status = Command::new("bash")
        .arg(&script)
        .args(["--target", target.name, "--sdk"])
        .arg(&sysroot)
        .arg("--out")
        .arg(&root)
        .current_dir(tree)
        .status()
        .map_err(|e| format!("error: {}: cannot run bash: {e}", m.name))?;
    if !status.success() {
        return Err(format!(
            "error: E-RECIPE: {}: {} failed with {status}",
            m.name, m.recipe
        ));
    }
    let declared = files(m, target);
    let mut made = BTreeSet::new();
    walk(&root, &root, &mut made)?;
    let wanted: BTreeSet<String> = declared.iter().cloned().collect();
    let list = |names: Vec<&String>| {
        names
            .iter()
            .map(|name| name.as_str())
            .collect::<Vec<_>>()
            .join(", ")
    };
    let missing = list(wanted.difference(&made).collect());
    let extra = list(made.difference(&wanted).collect());
    if !missing.is_empty() || !extra.is_empty() {
        return Err(format!(
            "error: E-RECIPE: {}: {} and the manifest differ\n       not installed: {}\n       \
             not in the manifest: {}",
            m.name,
            m.recipe,
            if missing.is_empty() { "-" } else { &missing },
            if extra.is_empty() { "-" } else { &extra },
        ));
    }
    let cpu = macho::cpu(target.arch).ok_or_else(|| {
        format!(
            "error: E-RECIPE: {}: {} has no Mach-O libraries",
            m.name, target.name
        )
    })?;
    for library in libraries(m, target) {
        let path = root.join(&library);
        macho::check(
            &path,
            &macho::Expect {
                cpu,
                filetype: "DYLIB",
                build_version: true,
                dylinker: false,
            },
        )?;
        let name = macho::install_name(&path)?;
        if name != format!("/{library}") {
            return Err(format!(
                "error: E-RECIPE: {}: {library} has the install name {name}",
                m.name
            ));
        }
    }
    for file in &declared {
        let to = build.join(output(m, file));
        if let Some(parent) = to.parent() {
            std::fs::create_dir_all(parent)
                .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
        }
        keep(&root.join(file), &to)?;
    }
    Ok(())
}

/// `<runs>/<n>`, the first that is not there.
fn new_run(runs: &Path) -> Result<PathBuf, String> {
    std::fs::create_dir_all(runs).map_err(|e| format!("error: create {}: {e}", runs.display()))?;
    for n in 1u32.. {
        let dir = runs.join(n.to_string());
        match std::fs::create_dir(&dir) {
            Ok(()) => return Ok(dir),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
            Err(e) => return Err(format!("error: create {}: {e}", dir.display())),
        }
    }
    unreachable!("the numbers do not run out")
}

/// The files below `dir`, relative to `top`. A link or a device is none of the files that a
/// manifest can name, so it is refused.
fn walk(top: &Path, dir: &Path, files: &mut BTreeSet<String>) -> Result<(), String> {
    let failed = |e: std::io::Error| format!("error: read {}: {e}", dir.display());
    for entry in std::fs::read_dir(dir).map_err(failed)? {
        let path = entry.map_err(failed)?.path();
        let kind = std::fs::symlink_metadata(&path)
            .map_err(failed)?
            .file_type();
        if kind.is_dir() {
            walk(top, &path, files)?;
        } else if kind.is_file() {
            let name = path.strip_prefix(top).expect("below the top");
            files.insert(name.to_string_lossy().into_owned());
        } else {
            return Err(format!(
                "error: E-RECIPE: {} is not a regular file",
                path.display()
            ));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::manifest::parse;

    const GOOD: &str = "name = \"swift\"\nlayer = \"foundation\"\nlicense = \"Apache-2.0\"\n\
                        state = \"working\"\nkind = \"libraries\"\nsources = []\n\
                        recipe = \"Tools/build.sh\"\nrecipe_inputs = [\"Tools\"]\n\
                        libraries = [\"usr/lib/swift/libswiftCore.dylib\"]\n\
                        installs = [\"usr/lib/swift/Swift.swiftmodule/$arch.swiftinterface\"]\n\
                        targets = [\"arm64-graphyx\"]\n";

    #[test]
    fn a_libraries_component_names_what_its_recipe_installs() {
        let m = parse(GOOD).expect("parses");
        let target = crate::flags::target("arm64-graphyx").unwrap();
        assert_eq!(
            files(&m, target),
            [
                "usr/lib/swift/libswiftCore.dylib",
                "usr/lib/swift/Swift.swiftmodule/arm64.swiftinterface"
            ]
        );
        assert_eq!(libraries(&m, target).len(), 1);
    }

    #[test]
    fn a_manifest_that_says_too_little_or_too_much_is_refused() {
        for (from, to, why) in [
            ("recipe = \"Tools/build.sh\"\n", "", "needs a recipe"),
            (
                "libraries = [\"usr/lib/swift/libswiftCore.dylib\"]\n",
                "",
                "needs a recipe and the libraries",
            ),
            ("targets = [\"arm64-graphyx\"]\n", "", "names its targets"),
            (
                "kind = \"libraries\"",
                "kind = \"data\"",
                "a recipe builds a host-tool or libraries",
            ),
            (
                "kind = \"libraries\"\nsources = []\nrecipe = \"Tools/build.sh\"",
                "kind = \"data\"\nsources = []",
                "only kind 'libraries'",
            ),
            ("sources = []", "sources = [\"a.c\"]", "lists no sources"),
            ("usr/lib/swift/libswiftCore", "/usr/libswiftCore", "no path"),
            (
                "usr/lib/swift/libswiftCore",
                "usr/../libswiftCore",
                "no path",
            ),
            ("$arch", "$name", "no path"),
            (
                "installs = [",
                "installs = [\"usr/lib/swift/libswiftCore.dylib\", ",
                "twice",
            ),
            ("[\"Tools\"]", "[\"../Tools\"]", "recipe_inputs"),
        ] {
            assert!(GOOD.contains(from), "{from}");
            let err = parse(&GOOD.replace(from, to)).unwrap_err();
            assert!(err.contains(why), "{to}: {err}");
        }
    }
}
