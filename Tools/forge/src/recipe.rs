// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! A component of kind `upstream` (ADR-565): a recipe, which is a script, builds its libraries
//! for a target with upstream's own build system. The manifest names every file the recipe
//! installs, by its path from the root of the volume: `libraries` has the dylibs, each with that
//! path as its install name, and `installs` the rest. `$arch` in a name is the target's
//! architecture.
//!
//! What a recipe is given, in a new directory `build/<target>/<name>/runs/<n>`:
//!
//! - `tree`: a copy of the script and of `recipe_inputs`, and a `VENDORS` with the entries that
//!   `recipe_vendors` names. The script runs there, so a path that is not declared is not there.
//! - `sdk`: the headers that the component's dependencies stage, and a text stub for each of
//!   their dylibs. The dylibs are not there, so a change that leaves the interface of a
//!   dependency as it was builds nothing again.
//! - `root`: empty, for the files.
//! - a key: the hash of the target, `tree` and `sdk`. ninja's edge has the same inputs.
//!
//! This is no sandbox: a script can still open an absolute path or the network.

use crate::codesign::sha256;
use crate::flags::{Target, SYSROOT};
use crate::macho;
use crate::manifest::Manifest;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};
use std::process::Command;

pub const KIND: &str = "upstream";

/// Where the text stub of a staged library is kept: both relative to `build/<target>/`.
pub fn interface(staged: &str) -> String {
    let below = staged
        .strip_prefix(SYSROOT)
        .expect("a library is staged into the sysroot");
    format!("interface{below}.tbd")
}

/// Writes the text stub of a library: what a link against it can see, and no more.
pub fn write_interface(
    library: &Path,
    to: &Path,
    keep: impl Fn(&Path, &Path) -> Result<(), String>,
) -> Result<(), String> {
    let name = to.file_name().unwrap_or_default().to_string_lossy();
    let temp = to.with_file_name(format!(".{name}.forge-interface-{}", std::process::id()));
    let out = Command::new("llvm-readtapi")
        .arg("--filetype=tbd-v4")
        .arg(library)
        .arg("-o")
        .arg(&temp)
        .output()
        .map_err(|e| format!("error: cannot run llvm-readtapi: {e}"))?;
    if !out.status.success() {
        return Err(format!(
            "error: E-RECIPE: llvm-readtapi {} failed: {}",
            library.display(),
            String::from_utf8_lossy(&out.stderr).trim()
        ));
    }
    keep(&temp, to)?;
    std::fs::remove_file(&temp).map_err(|e| format!("error: remove {}: {e}", temp.display()))
}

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

/// What the manifest of an `upstream` component has to say, and what only it may say.
pub fn check_schema(m: &Manifest) -> Result<(), String> {
    let own = [
        ("libraries", m.libraries.is_empty()),
        ("installs", m.installs.is_empty()),
        ("recipe_inputs", m.recipe_inputs.is_empty()),
        ("recipe_vendors", m.recipe_vendors.is_empty()),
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

/// True for a file that does not belong in the SDK.
pub type Leave<'a> = &'a dyn Fn(&Path) -> bool;

/// What `run` needs of the rest of forge.
pub struct Hooks<'a> {
    /// Fills a directory with what the dependencies stage, without the files it is told to leave.
    pub headers: &'a dyn Fn(&Path, Leave) -> Result<(), String>,
    /// Copies a file, and leaves one with the same bytes alone.
    pub keep: &'a dyn Fn(&Path, &Path) -> Result<(), String>,
    /// The text of `VENDORS` with these entries only.
    pub vendors: &'a dyn Fn(&[String]) -> Result<String, String>,
}

/// Runs the recipe of `m` and keeps what it made.
pub fn run(
    tree: &Path,
    build: &Path,
    m: &Manifest,
    manifests: &BTreeMap<String, Manifest>,
    target: &Target,
    hooks: &Hooks,
) -> Result<(), String> {
    let dir = new_run(&build.join(&m.name).join("runs"))?;
    let [inputs, sdk, root, home, temp] =
        ["tree", "sdk", "root", "home", "tmp"].map(|d| dir.join(d));
    for made in [&inputs, &sdk, &root, &home, &temp] {
        std::fs::create_dir(made).map_err(|e| format!("error: create {}: {e}", made.display()))?;
    }
    for path in std::iter::once(&m.recipe).chain(&m.recipe_inputs) {
        copy_input(tree, &inputs, path, &m.name)?;
    }
    inside(&inputs, &inputs, &m.name)?;
    if !m.recipe_vendors.is_empty() {
        let to = inputs.join("VENDORS");
        std::fs::write(&to, (hooks.vendors)(&m.recipe_vendors)?)
            .map_err(|e| format!("error: write {}: {e}", to.display()))?;
    }
    (hooks.headers)(&sdk, &is_library)?;
    for name in closure(m, manifests) {
        place_interfaces(build, name, &sdk)?;
    }
    let key = key(target, &[("tree", &inputs), ("sdk", &sdk)])?;
    println!("recipe: {}: key {key}", m.name);
    // What the caller's shell happens to have set must not reach the build.
    let mut command = Command::new("bash");
    command
        .args(["-c", "umask 022; exec bash \"$@\"", "recipe"])
        .arg(&m.recipe)
        .args(["--target", target.name, "--key", &key, "--sdk"])
        .arg(&sdk)
        .arg("--out")
        .arg(&root)
        .arg("--cache")
        .arg(tree.join("build/toolchain"))
        .current_dir(&inputs)
        .env_clear()
        .env("PATH", std::env::var_os("PATH").unwrap_or_default())
        .env("HOME", &home)
        .env("TMPDIR", &temp)
        .env("LC_ALL", "C")
        .env("TZ", "UTC")
        .env("SOURCE_DATE_EPOCH", "1");
    match std::env::var(MODE).as_deref() {
        Err(std::env::VarError::NotPresent) | Ok("") => {}
        Ok(mode @ ("restore-only" | "verify")) => {
            command.arg(format!("--{mode}"));
        }
        _ => return Err(format!("error: {MODE} must be restore-only or verify")),
    }
    let status = command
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
        (hooks.keep)(&root.join(file), &to)?;
    }
    println!(
        "recipe: {}: {} files kept; {} holds {} KiB",
        m.name,
        declared.len(),
        dir.display(),
        size(&dir)?.div_ceil(1024)
    );
    Ok(())
}

/// The environment variable that asks a recipe for something other than its files:
/// `restore-only` fails if they are not in the cache, `verify` builds them again and compares.
const MODE: &str = "FORGE_RECIPE_MODE";

/// Copies a file or a directory of the tree to the same place in `copy`, modes and links included.
fn copy_input(tree: &Path, copy: &Path, path: &str, name: &str) -> Result<(), String> {
    let (from, to) = (tree.join(path), copy.join(path));
    let failed = |e: std::io::Error| format!("error: E-RECIPE: {name}: input {path}: {e}");
    if let Some(parent) = to.parent() {
        std::fs::create_dir_all(parent).map_err(failed)?;
    }
    let kind = std::fs::symlink_metadata(&from)
        .map_err(failed)?
        .file_type();
    if kind.is_symlink() {
        let target = std::fs::read_link(&from).map_err(failed)?;
        // One input may be below another, and is there already then.
        if std::fs::read_link(&to).is_ok_and(|old| old == target) {
            return Ok(());
        }
        std::os::unix::fs::symlink(target, &to).map_err(failed)
    } else if kind.is_dir() {
        std::fs::create_dir_all(&to).map_err(failed)?;
        for entry in std::fs::read_dir(&from).map_err(failed)? {
            let entry = entry.map_err(failed)?.file_name();
            copy_input(
                tree,
                copy,
                &format!("{path}/{}", entry.to_string_lossy()),
                name,
            )?;
        }
        Ok(())
    } else if kind.is_file() {
        std::fs::copy(&from, &to).map(|_| ()).map_err(failed)
    } else {
        Err(format!(
            "error: E-RECIPE: {name}: input {path} is not a file, a directory or a link"
        ))
    }
}

/// Refuses a link in `dir` that leads out of `top`, or to nothing.
fn inside(top: &Path, dir: &Path, name: &str) -> Result<(), String> {
    let whole = std::fs::canonicalize(top).map_err(|e| format!("error: {}: {e}", top.display()))?;
    for (path, kind) in entries(dir)? {
        if kind.is_symlink() && !std::fs::canonicalize(&path).is_ok_and(|p| p.starts_with(&whole)) {
            return Err(format!(
                "error: E-RECIPE: {name}: the link {} leads out of what the manifest declares",
                path.strip_prefix(top).unwrap_or(&path).display()
            ));
        }
        if kind.is_dir() {
            inside(top, &path, name)?;
        }
    }
    Ok(())
}

/// What is in `dir`, by name.
fn entries(dir: &Path) -> Result<Vec<(PathBuf, std::fs::FileType)>, String> {
    let failed = |e: std::io::Error| format!("error: read {}: {e}", dir.display());
    let mut found = Vec::new();
    for entry in std::fs::read_dir(dir).map_err(failed)? {
        let entry = entry.map_err(failed)?;
        found.push((entry.path(), entry.file_type().map_err(failed)?));
    }
    found.sort_by(|a, b| a.0.cmp(&b.0));
    Ok(found)
}

/// Whether a file, or what a link names, is code to link against and not text.
fn is_library(path: &Path) -> bool {
    use std::io::Read;
    let mut magic = [0u8; 4];
    path.is_file()
        && std::fs::File::open(path)
            .and_then(|mut f| f.read_exact(&mut magic))
            .is_ok()
        && (magic == 0xfeed_facfu32.to_le_bytes() || &magic == b"!<ar")
}

/// Puts the text stub of each dylib that `component` stages where the dylib would be, under each
/// of its names.
fn place_interfaces(build: &Path, component: &str, sdk: &Path) -> Result<(), String> {
    let part = build.join(SYSROOT).join(component);
    let Ok(whole) = std::fs::canonicalize(build) else {
        return Ok(());
    };
    let mut pending: Vec<PathBuf> = ["usr", "System"]
        .iter()
        .map(|root| part.join(root))
        .filter(|dir| dir.is_dir())
        .collect();
    while let Some(dir) = pending.pop() {
        for (path, kind) in entries(&dir)? {
            if kind.is_dir() {
                pending.push(path);
                continue;
            }
            if !is_library(&path) {
                continue;
            }
            let real = std::fs::canonicalize(&path)
                .map_err(|e| format!("error: read {}: {e}", path.display()))?;
            // A stub dylib that forge made from a hand-written .tbd has no interface here: the
            // real library stands for it.
            let Some(stub) = real
                .strip_prefix(&whole)
                .ok()
                .map(|staged| build.join(interface(&staged.to_string_lossy())))
                .filter(|stub| stub.is_file())
            else {
                continue;
            };
            let rel = path.strip_prefix(&part).expect("below the part");
            let name = rel.to_string_lossy();
            let to = sdk.join(format!(
                "{}.tbd",
                name.strip_suffix(".dylib").unwrap_or(&name)
            ));
            if let Some(parent) = to.parent() {
                std::fs::create_dir_all(parent)
                    .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
            }
            std::fs::copy(&stub, &to)
                .map_err(|e| format!("error: copy {}: {e}", stub.display()))?;
        }
    }
    Ok(())
}

/// The hash of the target and of every file, mode and link below the directories.
fn key(target: &Target, dirs: &[(&str, &Path)]) -> Result<String, String> {
    use std::os::unix::fs::PermissionsExt;
    let hex = |hash: [u8; 32]| hash.iter().map(|b| format!("{b:02x}")).collect::<String>();
    let mut list = format!("forge recipe 1\ntarget {}\n", target.name);
    for (label, top) in dirs {
        let mut pending = vec![top.to_path_buf()];
        let mut lines = Vec::new();
        while let Some(dir) = pending.pop() {
            for (path, kind) in entries(&dir)? {
                let failed = |e: std::io::Error| format!("error: read {}: {e}", path.display());
                let rel = path
                    .strip_prefix(top)
                    .expect("below the top")
                    .display()
                    .to_string();
                if kind.is_dir() {
                    pending.push(path);
                } else if kind.is_symlink() {
                    let to = std::fs::read_link(&path).map_err(failed)?;
                    lines.push(format!(
                        "{label}/{rel:?} link {:?}\n",
                        to.display().to_string()
                    ));
                } else {
                    let runs = std::fs::metadata(&path)
                        .map_err(failed)?
                        .permissions()
                        .mode()
                        & 0o111;
                    let hash = hex(sha256(&std::fs::read(&path).map_err(failed)?));
                    lines.push(format!("{label}/{rel:?} {} {hash}\n", runs != 0));
                }
            }
        }
        lines.sort();
        list.extend(lines);
    }
    Ok(hex(sha256(list.as_bytes())))
}

/// The bytes of the files below `dir`.
fn size(dir: &Path) -> Result<u64, String> {
    let mut sum = 0;
    for (path, kind) in entries(dir)? {
        sum += if kind.is_dir() {
            size(&path)?
        } else {
            std::fs::symlink_metadata(&path)
                .map(|m| m.len())
                .unwrap_or(0)
        };
    }
    Ok(sum)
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
                        state = \"working\"\nkind = \"upstream\"\nsources = []\n\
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
                "kind = \"upstream\"",
                "kind = \"data\"",
                "a recipe builds a host-tool or an upstream component",
            ),
            (
                "kind = \"upstream\"\nsources = []\nrecipe = \"Tools/build.sh\"",
                "kind = \"data\"\nsources = []",
                "only kind 'upstream'",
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
