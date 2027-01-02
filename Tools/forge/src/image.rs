// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge image`: a root volume from what the build made (ADR-187).
//!
//! `image.toml` names the programs of the volume and where each goes. What they
//! load is not named: forge reads each file's load commands and takes the
//! libraries and the dynamic linker from the components that provide them, to
//! the paths of their install names, so a volume cannot lack a library that one
//! of its files needs. Every Mach-O file is signed where it lies, and `cdhashes`
//! lists the result for the trust cache, without which the kernel runs none;
//! `user-cdhashes` lists the programs `user` names, which a trust cache
//! accepts without making them part of the system.

use crate::codesign;
use crate::flags::Target;
use crate::macho;
use crate::manifest::Manifest;
use crate::ninja;
use serde::Deserialize;
use std::collections::{BTreeMap, BTreeSet};
use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::Command;

/// `Tests/images/<name>/image.toml` for a test image, `Images/<name>/image.toml`
/// for an OS image.
#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Spec {
    /// The volume's name.
    pub volume: String,
    /// Store the files compressed, as macOS keeps its system volume.
    #[serde(default)]
    pub compress: bool,
    /// Components to build, beyond the programs and what they are linked to.
    /// A library among them is in the volume also when nothing loads it.
    #[serde(default)]
    pub components: Vec<String>,
    /// Path in the volume -> component.
    pub programs: BTreeMap<String, String>,
    /// Path -> mode, in octal. The directories that hold files need no entry.
    #[serde(default)]
    pub directories: BTreeMap<String, String>,
    /// Path -> what the symbolic link there says.
    #[serde(default)]
    pub links: BTreeMap<String, String>,
    /// Path -> "<component>:<path in its build>". A file, or a directory and
    /// all below it, copied as it is: not Mach-O, so neither signed nor in the
    /// trust cache. The build makes it with a generate step or a rule.
    #[serde(default)]
    pub files: BTreeMap<String, String>,
    /// Path of a program -> the entitlements plist embedded in its signature
    /// and covered by its code directory (ADR-381), relative to the tree.
    #[serde(default)]
    pub entitlements: BTreeMap<String, String>,
    /// Mach-O files that are trusted without being part of the system
    /// (ADR-790): their hashes are listed in `user-cdhashes`, for a trust
    /// cache entry without the platform flag. A program, or the install name
    /// of a library in the volume. Every other Mach-O file is system code.
    #[serde(default)]
    pub user: Vec<String>,
    /// Mach-O files that are signed and in no list, so in no trust cache.
    #[serde(default)]
    pub untrusted: Vec<String>,
    /// Programs signed with the runtime flag (ADR-798).
    #[serde(default)]
    pub runtime: Vec<String>,
}

impl Spec {
    pub fn parse(text: &str) -> Result<Spec, String> {
        let spec: Spec = toml::from_str(text).map_err(|e| format!("error: E-SCHEMA: {e}"))?;
        if spec.volume.is_empty() {
            return Err(String::from("error: E-SCHEMA: volume is empty"));
        }
        if spec.programs.is_empty() {
            return Err(String::from("error: E-SCHEMA: programs is empty"));
        }
        let mut seen = BTreeSet::new();
        for path in spec
            .programs
            .keys()
            .chain(spec.directories.keys())
            .chain(spec.links.keys())
            .chain(spec.files.keys())
        {
            check_path(path).map_err(|e| format!("error: E-SCHEMA: {e}"))?;
            if !seen.insert(path) {
                return Err(format!("error: E-SCHEMA: '{path}' is named twice"));
            }
        }
        for (path, mode) in &spec.directories {
            mode_of(mode).ok_or_else(|| {
                format!("error: E-SCHEMA: '{mode}', the mode of '{path}', is not octal")
            })?;
        }
        for (path, value) in &spec.files {
            if file_source(value).is_none() {
                return Err(format!(
                    "error: E-SCHEMA: '{value}', the file at '{path}', is not '<component>:<relative path>'"
                ));
            }
        }
        for path in &spec.runtime {
            if !spec.programs.contains_key(path) {
                return Err(format!(
                    "error: E-SCHEMA: '{path}' is in runtime but is not a program"
                ));
            }
        }
        let mut trust = BTreeSet::new();
        for path in spec.user.iter().chain(&spec.untrusted) {
            check_path(path).map_err(|e| format!("error: E-SCHEMA: {e}"))?;
            if !trust.insert(path) {
                return Err(format!(
                    "error: E-SCHEMA: '{path}' is named twice in user and untrusted"
                ));
            }
        }
        for (path, plist) in &spec.entitlements {
            if !spec.programs.contains_key(path) {
                return Err(format!(
                    "error: E-SCHEMA: '{path}' has entitlements but is not a program"
                ));
            }
            if plist.is_empty() || plist.split('/').any(|p| matches!(p, "" | "." | "..")) {
                return Err(format!(
                    "error: E-SCHEMA: '{plist}', the entitlements of '{path}', is not a repository path"
                ));
            }
        }
        Ok(spec)
    }

    /// What to build for this image.
    pub fn components(&self) -> Vec<String> {
        let names: BTreeSet<&str> = self
            .components
            .iter()
            .map(String::as_str)
            .chain(self.programs.values().map(String::as_str))
            .chain(
                self.files
                    .values()
                    .map(|value| &value[..value.find(':').expect("the schema checked it")]),
            )
            .collect();
        names.into_iter().map(str::to_string).collect()
    }
}

/// "<component>:<relative path>": the component whose build holds the file,
/// and where below it, without '.', '..' or empty parts.
fn file_source(text: &str) -> Option<(&str, &str)> {
    let (component, from) = text.split_once(':')?;
    let parts = |path: &str| path.split('/').all(|p| !matches!(p, "" | "." | ".."));
    let name =
        !component.is_empty() && component != "." && component != ".." && !component.contains('/');
    (name && !from.is_empty() && !from.starts_with('/') && parts(from)).then_some((component, from))
}

/// A path of the volume names one place below its root, in one spelling.
fn check_path(path: &str) -> Result<(), String> {
    let named = path.strip_prefix('/').is_some_and(|rest| {
        rest.split('/')
            .all(|part| !matches!(part, "" | "." | "..") && !part.contains('\0'))
    });
    if named {
        Ok(())
    } else {
        Err(format!(
            "'{path}' is not an absolute path without '.', '..' and empty parts"
        ))
    }
}

fn mode_of(text: &str) -> Option<u32> {
    let mode = u32::from_str_radix(text, 8).ok()?;
    (mode <= 0o7777 && text.bytes().all(|b| b.is_ascii_digit())).then_some(mode)
}

pub fn load(tree: &Path, name: &str) -> Result<Spec, String> {
    if name.is_empty() || name.contains('/') || name.starts_with('.') {
        return Err(String::from(
            "error: E-USAGE: forge image [-t <target>] <name>",
        ));
    }
    for base in ["Tests/images", "Images"] {
        let path = tree.join(base).join(name).join("image.toml");
        if path.is_file() {
            let text = std::fs::read_to_string(&path)
                .map_err(|e| format!("error: read {}: {e}", path.display()))?;
            return Spec::parse(&text).map_err(|e| format!("{e}\n       in {}", path.display()));
        }
    }
    Err(format!(
        "error: E-IMAGE: no image named '{name}' (Tests/images/{name}/image.toml or Images/{name}/image.toml)"
    ))
}

/// A file of the volume: what the build made, and whose it is.
#[derive(Debug, Clone, PartialEq)]
struct Source {
    component: String,
    file: PathBuf,
}

/// Every Mach-O file of the volume by its path: the programs, the libraries
/// among the named components, and all that these load, and so on.
fn select(
    spec: &Spec,
    providers: &BTreeMap<String, Source>,
    programs: &BTreeMap<String, Source>,
    loads: &dyn Fn(&Path) -> Result<Vec<macho::Load>, String>,
) -> Result<BTreeMap<String, Source>, String> {
    let mut files = programs.clone();
    for (path, source) in providers {
        if spec.components.contains(&source.component)
            && files.insert(path.clone(), source.clone()).is_some()
        {
            return Err(format!(
                "error: E-IMAGE: a program and {} are both at {path}",
                source.component
            ));
        }
    }
    let mut queue: Vec<String> = files.keys().cloned().collect();
    while let Some(path) = queue.pop() {
        for load in loads(&files[&path].file)? {
            if files.contains_key(&load.name) {
                continue;
            }
            match providers.get(&load.name) {
                Some(source) => {
                    files.insert(load.name.clone(), source.clone());
                    queue.push(load.name);
                }
                // dyld starts a program without a weakly linked library.
                None if load.weak => {}
                None => {
                    return Err(format!(
                        "error: E-IMAGE: {path} loads {}, which no component built for this image \
                         provides; name one under components",
                        load.name
                    ));
                }
            }
        }
    }
    Ok(files)
}

/// The names of the libraries and of the dynamic linker that `order` built.
fn providers(
    manifests: &BTreeMap<String, Manifest>,
    order: &[String],
    target: &Target,
    build_dir: &Path,
) -> BTreeMap<String, Source> {
    order
        .iter()
        .map(|name| &manifests[name])
        .filter(|m| matches!(m.kind.as_str(), "dylib" | "framework" | "dynamic-linker"))
        .filter(|m| m.install_name.starts_with('/'))
        .filter_map(|m| {
            let source = Source {
                component: m.name.clone(),
                file: build_dir.join(ninja::output_path(m, target)?),
            };
            Some((m.install_name.clone(), source))
        })
        .collect()
}

/// `<build>/images/<name>-<n>`, the first that is not there: a run writes over
/// nothing that an earlier one made.
fn new_directory(build_dir: &Path, name: &str) -> Result<PathBuf, String> {
    let images = build_dir.join("images");
    std::fs::create_dir_all(&images)
        .map_err(|e| format!("error: create {}: {e}", images.display()))?;
    for n in 1u32.. {
        let dir = images.join(format!("{name}-{n}"));
        match std::fs::create_dir(&dir) {
            Ok(()) => return Ok(dir),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
            Err(e) => return Err(format!("error: create {}: {e}", dir.display())),
        }
    }
    unreachable!("the numbers do not run out")
}

/// What `forge build` left: the components in `order`, below `dir`.
pub struct Built<'a> {
    pub manifests: &'a BTreeMap<String, Manifest>,
    pub order: &'a [String],
    pub target: &'a Target,
    pub dir: &'a Path,
}

/// A directory of files that forge did not build, for the image.
#[derive(Clone, Copy)]
pub enum Extra<'a> {
    None,
    /// Each Mach-O file is signed here and trusted as user code.
    Add(&'a Path),
    /// Each file goes in with the bytes it has: a signature it carries is the
    /// one it runs under, and a file without one is named and not trusted.
    Keep(&'a Path),
}

/// Makes the image from what is built and, with `extra`, from a directory of
/// other files; returns its directory, which holds `root/`, `root.img`,
/// `cdhashes` and `user-cdhashes`.
pub fn make(
    tree: &Path,
    built: &Built,
    name: &str,
    spec: &Spec,
    extra: Extra,
) -> Result<PathBuf, String> {
    let Built {
        manifests,
        order,
        target,
        dir: build_dir,
    } = *built;
    let mut programs = BTreeMap::new();
    for (path, component) in &spec.programs {
        let m = &manifests[component];
        let output = (m.kind == "executable")
            .then(|| ninja::output_path(m, target))
            .flatten()
            .ok_or_else(|| {
                format!(
                    "error: E-IMAGE: {component} at {path} is a {}, not an executable",
                    m.kind
                )
            })?;
        let source = Source {
            component: component.clone(),
            file: build_dir.join(output),
        };
        programs.insert(path.clone(), source);
    }
    let files = select(
        spec,
        &providers(manifests, order, target, build_dir),
        &programs,
        &macho::loads,
    )?;

    let out = new_directory(build_dir, name)?;
    let root = out.join("root");
    std::fs::create_dir(&root).map_err(|e| format!("error: create {}: {e}", root.display()))?;
    set_mode(&root, 0o755)?;
    for (path, mode) in &spec.directories {
        directory(&root, path)?;
        set_mode(
            &below(&root, path),
            mode_of(mode).expect("the schema checked it"),
        )?;
    }
    for path in spec.user.iter().chain(&spec.untrusted) {
        if !files.contains_key(path) {
            return Err(format!(
                "error: E-IMAGE: '{path}' is in user or untrusted but is no Mach-O file of the image"
            ));
        }
    }
    let mut hashes = String::new();
    let mut user_hashes = String::new();
    for (path, source) in &files {
        let file = below(&root, path);
        if let Some((parent, _)) = path.rsplit_once('/') {
            directory(&root, parent)?;
        }
        std::fs::copy(&source.file, &file)
            .map_err(|e| format!("error: copy {} to {path}: {e}", source.file.display()))?;
        set_mode(&file, 0o755)?;
        let m = &manifests[&source.component];
        let identifier = if m.bundle_id.is_empty() {
            let base = path.rsplit('/').next().unwrap_or(path);
            format!(
                "org.graphyx.{}",
                base.strip_suffix(".dylib").unwrap_or(base)
            )
        } else {
            m.bundle_id.clone()
        };
        let entitlements = match spec.entitlements.get(path) {
            Some(plist) => Some(
                std::fs::read(tree.join(plist))
                    .map_err(|e| format!("error: E-IMAGE: read {plist}: {e}"))?,
            ),
            None => None,
        };
        let options = codesign::Options {
            runtime: spec.runtime.contains(path),
            library_validation: false,
            page_shift: None,
        };
        let cdhash =
            codesign::sign_and_hash_with(&file, &identifier, entitlements.as_deref(), options)?;
        if spec.user.contains(path) {
            user_hashes.push_str(&format!("{cdhash} {path}\n"));
        } else if !spec.untrusted.contains(path) {
            hashes.push_str(&format!("{cdhash} {path}\n"));
        }
    }
    for (path, value) in &spec.files {
        if files.contains_key(path) {
            return Err(format!(
                "error: E-IMAGE: a Mach-O file and the data file {value} are both at {path}"
            ));
        }
        let (component, from) = file_source(value).expect("the schema checked it");
        let source = build_dir.join(component).join(from);
        if let Some((parent, _)) = path.rsplit_once('/') {
            directory(&root, parent)?;
        }
        copy_data(&source, &below(&root, path))
            .map_err(|e| format!("error: E-IMAGE: {path}: {e}"))?;
    }
    for (path, to) in &spec.links {
        if let Some((parent, _)) = path.rsplit_once('/') {
            directory(&root, parent)?;
        }
        std::os::unix::fs::symlink(to, below(&root, path))
            .map_err(|e| format!("error: link {path}: {e}"))?;
    }
    let added = match extra {
        Extra::None => 0,
        Extra::Add(from) => add_tree(from, from, &root, &mut user_hashes)?,
        Extra::Keep(from) => {
            let mut unsigned = Vec::new();
            let kept = keep_tree(from, from, &root, &mut user_hashes, &mut unsigned)?;
            for line in &unsigned {
                println!("image: {name}: not trusted: {line}");
            }
            kept
        }
    };
    let list = out.join("cdhashes");
    std::fs::write(&list, hashes).map_err(|e| format!("error: write {}: {e}", list.display()))?;
    let list = out.join("user-cdhashes");
    std::fs::write(&list, user_hashes)
        .map_err(|e| format!("error: write {}: {e}", list.display()))?;
    write_volume(tree, &out, &root, spec)?;
    println!(
        "image: {name}: {} Mach-O files, {}",
        files.len() + added,
        out.join("root.img").display()
    );
    Ok(out)
}

fn below(root: &Path, path: &str) -> PathBuf {
    root.join(path.trim_start_matches('/'))
}

fn set_mode(path: &Path, mode: u32) -> Result<(), String> {
    std::fs::set_permissions(path, std::fs::Permissions::from_mode(mode))
        .map_err(|e| format!("error: set the mode of {}: {e}", path.display()))
}

/// Copies a data file, or a directory and all below it, with the modes 644
/// for files and 755 for directories whatever the umask here is.
fn copy_data(from: &Path, to: &Path) -> Result<(), String> {
    let meta = std::fs::metadata(from).map_err(|e| format!("{}: {e}", from.display()))?;
    if meta.is_dir() {
        std::fs::create_dir(to).map_err(|e| format!("create {}: {e}", to.display()))?;
        set_mode(to, 0o755)?;
        let mut entries = std::fs::read_dir(from)
            .map_err(|e| format!("read {}: {e}", from.display()))?
            .collect::<Result<Vec<_>, _>>()
            .map_err(|e| format!("read {}: {e}", from.display()))?;
        entries.sort_by_key(|entry| entry.file_name());
        for entry in entries {
            copy_data(&entry.path(), &to.join(entry.file_name()))?;
        }
    } else if meta.is_file() {
        std::fs::copy(from, to).map_err(|e| format!("copy {}: {e}", from.display()))?;
        set_mode(to, 0o644)?;
    } else {
        return Err(format!(
            "{} is neither a file nor a directory",
            from.display()
        ));
    }
    Ok(())
}

/// Copies what is below `dir`, a part of `top`, to the same place below `root`:
/// files that something other than forge built, such as a test suite with a build
/// of its own. A Mach-O file is signed and listed in `hashes`, which the caller
/// keeps for code that is trusted without being part of the system (ADR-790):
/// such a suite starts its programs as a developer does, dyld variables included.
/// Returns how many there were. Nothing that is there already is written over.
fn add_tree(top: &Path, dir: &Path, root: &Path, hashes: &mut String) -> Result<usize, String> {
    let mut count = 0;
    let mut entries = std::fs::read_dir(dir)
        .map_err(|e| format!("error: E-IMAGE: read {}: {e}", dir.display()))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("error: E-IMAGE: read {}: {e}", dir.display()))?;
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let from = entry.path();
        let below_top = from.strip_prefix(top).expect("it is below top");
        let path = format!("/{}", below_top.display());
        let to = root.join(below_top);
        let kind = entry
            .file_type()
            .map_err(|e| format!("error: E-IMAGE: {}: {e}", from.display()))?;
        if kind.is_dir() {
            directory(root, &path)?;
            count += add_tree(top, &from, root, hashes)?;
            continue;
        }
        if !kind.is_file() || to.symlink_metadata().is_ok() {
            return Err(format!(
                "error: E-IMAGE: {} is not a plain file, or {path} is taken",
                from.display()
            ));
        }
        std::fs::copy(&from, &to)
            .map_err(|e| format!("error: copy {} to {path}: {e}", from.display()))?;
        if macho::loads(&to).is_err() {
            set_mode(&to, 0o644)?;
            continue;
        }
        set_mode(&to, 0o755)?;
        let base = path.rsplit('/').next().unwrap_or(&path);
        let cdhash = codesign::sign_and_hash(&to, &format!("org.graphyx.{base}"))?;
        // Two configurations of one test may give the same file, and a trust cache
        // has each hash once.
        if !hashes.contains(&cdhash) {
            hashes.push_str(&format!("{cdhash} {path}\n"));
        }
        count += 1;
    }
    Ok(count)
}

/// Copies what is below `dir`, a part of `top`, to the same place below `root`
/// and changes nothing: programs that were built and signed elsewhere, which are
/// to run as they were shipped. A file keeps its bytes and its permission bits.
///
/// A symbolic link stays one, with the target it has: the target is a path in
/// the image and is never followed here. A relative target that climbs above
/// the image's root is refused. Nothing is written through a link either: a
/// directory of the tree whose place in the image is a link, or a file, is
/// refused, and so is a file or link whose place is taken. So nothing is written
/// outside `root` and nothing that is there is replaced.
///
/// The hash of a Mach-O image whose signature matches its pages goes to
/// `hashes`, for code that is trusted without being part of the system
/// (ADR-790); one with no signature, or with one that does not match, is named
/// in `unsigned` with the reason. A universal file is read slice by slice, and
/// each slice is listed or named as a thin file is. Returns how many Mach-O
/// files there were.
fn keep_tree(
    top: &Path,
    dir: &Path,
    root: &Path,
    hashes: &mut String,
    unsigned: &mut Vec<String>,
) -> Result<usize, String> {
    use std::os::unix::fs::PermissionsExt;
    let mut count = 0;
    let mut entries = std::fs::read_dir(dir)
        .map_err(|e| format!("error: E-IMAGE: read {}: {e}", dir.display()))?
        .collect::<Result<Vec<_>, _>>()
        .map_err(|e| format!("error: E-IMAGE: read {}: {e}", dir.display()))?;
    entries.sort_by_key(|entry| entry.file_name());
    for entry in entries {
        let from = entry.path();
        let below_top = from.strip_prefix(top).expect("it is below top");
        let path = format!("/{}", below_top.display());
        let to = root.join(below_top);
        let kind = entry
            .file_type()
            .map_err(|e| format!("error: E-IMAGE: {}: {e}", from.display()))?;
        let there = to.symlink_metadata().ok();
        if kind.is_dir() {
            match there {
                None => {
                    std::fs::create_dir(&to)
                        .map_err(|e| format!("error: create {}: {e}", to.display()))?;
                    set_mode(&to, 0o755)?;
                }
                Some(meta) if meta.file_type().is_dir() => {}
                Some(_) => {
                    return Err(format!(
                        "error: E-IMAGE: {path} is a directory to keep, and the image has a link or a file there"
                    ));
                }
            }
            count += keep_tree(top, &from, root, hashes, unsigned)?;
            continue;
        }
        if there.is_some() {
            return Err(format!("error: E-IMAGE: {path} is taken"));
        }
        if kind.is_symlink() {
            let target = std::fs::read_link(&from)
                .map_err(|e| format!("error: E-IMAGE: {}: {e}", from.display()))?;
            if !stays_in_image(&path, &target) {
                return Err(format!(
                    "error: E-IMAGE: the link {path} to {} leads above the image's root",
                    target.display()
                ));
            }
            std::os::unix::fs::symlink(&target, &to)
                .map_err(|e| format!("error: link {path}: {e}"))?;
            continue;
        }
        if !kind.is_file() {
            return Err(format!(
                "error: E-IMAGE: {} is not a file, a directory or a link",
                from.display()
            ));
        }
        let mode = entry
            .metadata()
            .map_err(|e| format!("error: E-IMAGE: {}: {e}", from.display()))?
            .permissions()
            .mode()
            & 0o777;
        std::fs::copy(&from, &to)
            .map_err(|e| format!("error: copy {} to {path}: {e}", from.display()))?;
        set_mode(&to, mode)?;
        let data = std::fs::read(&to).map_err(|e| format!("error: read {path}: {e}"))?;
        let slices = match macho::slices(&data) {
            Ok(Some(slices)) => slices,
            Ok(None) => continue,
            Err(why) => {
                count += 1;
                unsigned.push(format!("{path}: {why}"));
                continue;
            }
        };
        count += 1;
        let universal = slices.len() > 1 || slices[0].1 != (0..data.len());
        for (cpu, range) in slices {
            let name = if universal {
                format!("{path} (cpu type {cpu:#x})")
            } else {
                path.clone()
            };
            match codesign::carried_cdhash(&data[range]) {
                Ok(Some(cdhash)) => {
                    if !hashes.contains(&cdhash) {
                        hashes.push_str(&format!("{cdhash} {name}\n"));
                    }
                }
                Ok(None) => unsigned.push(format!("{name}: no signature")),
                Err(why) => unsigned.push(format!("{name}: {why}")),
            }
        }
    }
    Ok(count)
}

/// Whether a link at `path` of the image with this target names a place in the
/// image: an absolute target does, and a relative one does unless its `..`
/// climb above the root.
fn stays_in_image(path: &str, target: &Path) -> bool {
    use std::path::Component;
    if target.is_absolute() {
        return true;
    }
    let mut depth = path.split('/').filter(|part| !part.is_empty()).count() - 1;
    for part in target.components() {
        match part {
            Component::ParentDir if depth == 0 => return false,
            Component::ParentDir => depth -= 1,
            Component::Normal(_) => depth += 1,
            _ => {}
        }
    }
    true
}

/// Makes the directory and those above it, each with the mode 755 whatever the
/// umask here is.
fn directory(root: &Path, path: &str) -> Result<(), String> {
    let mut dir = root.to_path_buf();
    for part in path.split('/').filter(|part| !part.is_empty()) {
        dir.push(part);
        match std::fs::create_dir(&dir) {
            Ok(()) => set_mode(&dir, 0o755)?,
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists && dir.is_dir() => {}
            Err(e) => return Err(format!("error: create {}: {e}", dir.display())),
        }
    }
    Ok(())
}

/// The volume itself, by Boot/mkapfs, which is built beside it.
fn write_volume(tree: &Path, out: &Path, root: &Path, spec: &Spec) -> Result<(), String> {
    let mkapfs = out.join("mkapfs");
    run(Command::new("bash")
        .arg(tree.join("Boot/mkapfs/build.sh"))
        .arg("--out")
        .arg(&mkapfs))?;
    let mut command = Command::new(&mkapfs);
    if spec.compress {
        command.arg("-z");
    }
    run(command
        .args(["-n", &spec.volume])
        .arg(root)
        .arg(out.join("root.img")))
}

fn run(command: &mut Command) -> Result<(), String> {
    let program = command.get_program().to_string_lossy().into_owned();
    let status = command
        .status()
        .map_err(|e| format!("error: E-IMAGE: cannot run {program}: {e}"))?;
    if status.success() {
        Ok(())
    } else {
        Err(format!("error: E-IMAGE: {program}: {status}"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_added_tree_keeps_its_places_and_writes_over_nothing() {
        let dir = std::env::temp_dir().join(format!("forge-add-{}", std::process::id()));
        let (top, root) = (dir.join("top"), dir.join("root"));
        std::fs::create_dir_all(top.join("a/b")).unwrap();
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(top.join("a/b/list"), "x\n").unwrap();
        let mut hashes = String::new();
        assert_eq!(add_tree(&top, &top, &root, &mut hashes), Ok(0));
        assert_eq!(std::fs::read(root.join("a/b/list")).unwrap(), b"x\n");
        assert!(hashes.is_empty());
        assert!(add_tree(&top, &top, &root, &mut hashes).is_err());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_kept_tree_keeps_bytes_modes_and_links() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("forge-keep-{}", std::process::id()));
        let (top, root) = (dir.join("top"), dir.join("root"));
        std::fs::create_dir_all(top.join("bin")).unwrap();
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(top.join("bin/tool"), "#!/bin/sh\n").unwrap();
        set_mode(&top.join("bin/tool"), 0o750).unwrap();
        std::fs::write(top.join("bin/notes"), "x\n").unwrap();
        set_mode(&top.join("bin/notes"), 0o600).unwrap();
        std::os::unix::fs::symlink("tool", top.join("bin/alias")).unwrap();
        // A Mach-O header with no load commands: a program with no signature.
        let mut bare = vec![0u8; 64];
        bare[..4].copy_from_slice(&0xfeed_facfu32.to_le_bytes());
        bare[4..8].copy_from_slice(&0x0100_000cu32.to_le_bytes());
        bare[12..16].copy_from_slice(&2u32.to_le_bytes());
        std::fs::write(top.join("bin/bare"), &bare).unwrap();
        set_mode(&top.join("bin/bare"), 0o755).unwrap();

        let (mut hashes, mut unsigned) = (String::new(), Vec::new());
        let kept = keep_tree(&top, &top, &root, &mut hashes, &mut unsigned);
        let mode = |name: &str| {
            std::fs::symlink_metadata(root.join(name))
                .unwrap()
                .permissions()
                .mode()
                & 0o777
        };
        assert_eq!(
            std::fs::read(root.join("bin/tool")).unwrap(),
            b"#!/bin/sh\n"
        );
        assert_eq!(mode("bin/tool"), 0o750);
        assert_eq!(mode("bin/notes"), 0o600);
        assert_eq!(
            std::fs::read_link(root.join("bin/alias")).unwrap(),
            Path::new("tool")
        );
        assert_eq!(std::fs::read(root.join("bin/bare")).unwrap(), bare);
        assert_eq!(kept, Ok(1));
        assert_eq!(unsigned, ["/bin/bare: no signature"]);
        assert!(hashes.is_empty());
        assert!(keep_tree(&top, &top, &root, &mut hashes, &mut unsigned).is_err());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    /// A tree to keep with one entry made by `fill`, over an image root made by
    /// `before`; what keeping it gives, and the two directories.
    fn kept(
        tag: &str,
        before: impl Fn(&Path),
        fill: impl Fn(&Path),
    ) -> (Result<usize, String>, PathBuf, String, Vec<String>) {
        let dir = std::env::temp_dir().join(format!("forge-keep-{tag}-{}", std::process::id()));
        let (top, root) = (dir.join("top"), dir.join("root"));
        std::fs::create_dir_all(&top).unwrap();
        std::fs::create_dir_all(&root).unwrap();
        before(&root);
        fill(&top);
        let (mut hashes, mut unsigned) = (String::new(), Vec::new());
        let result = keep_tree(&top, &top, &root, &mut hashes, &mut unsigned);
        (result, dir, hashes, unsigned)
    }

    #[test]
    fn a_kept_link_names_a_place_in_the_image_and_is_never_followed() {
        use std::os::unix::fs::symlink;
        // Absolute: a path of the image. The host's /etc is not read.
        let (result, dir, ..) = kept(
            "abs",
            |_| {},
            |top| symlink("/etc/passwd", top.join("passwd")).unwrap(),
        );
        assert_eq!(result, Ok(0));
        assert_eq!(
            std::fs::read_link(dir.join("root/passwd")).unwrap(),
            Path::new("/etc/passwd")
        );
        std::fs::remove_dir_all(&dir).unwrap();

        // Out of the kept tree and still in the image.
        let (result, dir, ..) = kept(
            "out",
            |_| {},
            |top| {
                std::fs::create_dir(top.join("opt")).unwrap();
                symlink("../usr/lib/libz.dylib", top.join("opt/libz.dylib")).unwrap();
            },
        );
        assert_eq!(result, Ok(0));
        std::fs::remove_dir_all(&dir).unwrap();

        // Above the image's root.
        let (result, dir, ..) = kept(
            "above",
            |_| {},
            |top| {
                std::fs::create_dir(top.join("opt")).unwrap();
                symlink("../../host", top.join("opt/up")).unwrap();
            },
        );
        assert!(result.unwrap_err().contains("leads above the image's root"));
        assert!(dir.join("root/opt/up").symlink_metadata().is_err());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_kept_tree_writes_through_no_link_and_over_nothing() {
        use std::os::unix::fs::symlink;
        // The image has a link where the tree has a directory: nothing goes
        // through it, here to a directory outside the image.
        let (result, dir, ..) = kept(
            "through",
            |root| {
                std::fs::create_dir(root.join("../outside")).unwrap();
                symlink("../outside", root.join("tmp")).unwrap();
            },
            |top| {
                std::fs::create_dir(top.join("tmp")).unwrap();
                std::fs::write(top.join("tmp/file"), "x").unwrap();
            },
        );
        assert!(result
            .unwrap_err()
            .contains("the image has a link or a file there"));
        assert_eq!(std::fs::read_dir(dir.join("outside")).unwrap().count(), 0);
        std::fs::remove_dir_all(&dir).unwrap();

        // The image has a file of that name: it stays as it is.
        let (result, dir, ..) = kept(
            "taken",
            |root| std::fs::write(root.join("tool"), "the image's").unwrap(),
            |top| std::fs::write(top.join("tool"), "the tree's").unwrap(),
        );
        assert!(result.unwrap_err().contains("/tool is taken"));
        assert_eq!(
            std::fs::read(dir.join("root/tool")).unwrap(),
            b"the image's"
        );
        std::fs::remove_dir_all(&dir).unwrap();

        // The same for a link of the image, also one that leads nowhere.
        let (result, dir, ..) = kept(
            "taken-link",
            |root| symlink("nowhere", root.join("tool")).unwrap(),
            |top| std::fs::write(top.join("tool"), "the tree's").unwrap(),
        );
        assert!(result.unwrap_err().contains("/tool is taken"));
        assert!(!dir.join("nowhere").exists() && !dir.join("root/nowhere").exists());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_kept_universal_file_is_read_slice_by_slice() {
        // Two slices, each a bare header: neither has a signature.
        let slice = |cpu: u32| {
            let mut bare = vec![0u8; 64];
            bare[..4].copy_from_slice(&0xfeed_facfu32.to_le_bytes());
            bare[4..8].copy_from_slice(&cpu.to_le_bytes());
            bare
        };
        let mut fat = Vec::new();
        for word in [
            0xcafe_babeu32,
            2,
            0x0100_0007,
            3,
            64,
            64,
            0,
            0x0100_000c,
            0,
            128,
            64,
            0,
        ] {
            fat.extend_from_slice(&word.to_be_bytes());
        }
        fat.resize(64, 0);
        fat.extend_from_slice(&slice(0x0100_0007));
        fat.extend_from_slice(&slice(0x0100_000c));
        let whole = fat.clone();
        let (result, dir, hashes, unsigned) = kept(
            "fat",
            |_| {},
            |top| std::fs::write(top.join("both"), &whole).unwrap(),
        );
        assert_eq!(result, Ok(1));
        assert!(hashes.is_empty());
        assert_eq!(
            unsigned,
            [
                "/both (cpu type 0x1000007): no signature",
                "/both (cpu type 0x100000c): no signature"
            ]
        );
        assert_eq!(std::fs::read(dir.join("root/both")).unwrap(), fat);
        std::fs::remove_dir_all(&dir).unwrap();

        // Signed slices: each one's hash is listed, under its CPU.
        let (intel, arm) = (
            codesign::signed_image(0x0100_0007, 0x3000),
            codesign::signed_image(0x0100_000c, 0x3000),
        );
        let mut signed = Vec::new();
        let words = [
            0xcafe_babeu32,
            2,
            0x0100_0007,
            3,
            0x1000,
            intel.len() as u32,
            12,
            0x0100_000c,
            0,
            0x8000,
            arm.len() as u32,
            14,
        ];
        for word in words {
            signed.extend_from_slice(&word.to_be_bytes());
        }
        signed.resize(0x1000, 0);
        signed.extend_from_slice(&intel);
        signed.resize(0x8000, 0);
        signed.extend_from_slice(&arm);
        let (result, dir, hashes, unsigned) = kept(
            "fat-signed",
            |_| {},
            |top| std::fs::write(top.join("both"), &signed).unwrap(),
        );
        assert_eq!(result, Ok(1));
        assert!(unsigned.is_empty(), "{unsigned:?}");
        let lines: Vec<&str> = hashes.lines().collect();
        assert_eq!(lines.len(), 2);
        assert!(lines[0].ends_with(" /both (cpu type 0x1000007)"));
        assert!(lines[1].ends_with(" /both (cpu type 0x100000c)"));
        assert_eq!(
            lines[0].split(' ').next(),
            codesign::carried_cdhash(&intel).unwrap().as_deref()
        );
        std::fs::remove_dir_all(&dir).unwrap();

        // A slice that lies outside the file: named, not listed.
        let cut = fat[..100].to_vec();
        let (result, dir, hashes, unsigned) = kept(
            "fat-cut",
            |_| {},
            |top| std::fs::write(top.join("cut"), &cut).unwrap(),
        );
        assert_eq!(result, Ok(1));
        assert!(hashes.is_empty());
        assert_eq!(
            unsigned,
            ["/cut: a slice of a universal file lies outside it"]
        );
        std::fs::remove_dir_all(&dir).unwrap();

        // A Java class file has the same first bytes and is data.
        let mut class = 0xcafe_babeu32.to_be_bytes().to_vec();
        class.extend_from_slice(&52u32.to_be_bytes());
        class.resize(2048, 0);
        let (result, dir, _, unsigned) = kept(
            "class",
            |_| {},
            |top| std::fs::write(top.join("A.class"), &class).unwrap(),
        );
        assert_eq!(result, Ok(0));
        assert!(unsigned.is_empty());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    const USERLAND: &str = "volume = \"Test\"\ncompress = true\ncomponents = [\"dyld\"]\n\
                            [programs]\n\"/sbin/launchd\" = \"init\"\n\
                            [directories]\n\"/dev\" = \"755\"\n\"/private/tmp\" = \"1777\"\n\
                            [links]\n\"/tmp\" = \"private/tmp\"\n";

    fn source(component: &str) -> Source {
        Source {
            component: component.to_string(),
            file: PathBuf::from(component),
        }
    }

    fn load_of(name: &str, weak: bool) -> macho::Load {
        macho::Load {
            name: name.to_string(),
            weak,
        }
    }

    #[test]
    fn an_image_parses() {
        let spec = Spec::parse(USERLAND).expect("parses");
        assert_eq!(spec.components(), vec!["dyld", "init"]);
        assert_eq!(mode_of(&spec.directories["/private/tmp"]), Some(0o1777));
        assert!(spec.compress);
    }

    #[test]
    fn user_untrusted_and_runtime_name_files() {
        let good = format!(
            "user = [\"/sbin/launchd\", \"/usr/lib/a.dylib\"]\nuntrusted = [\"/usr/lib/b.dylib\"]\n\
             runtime = [\"/sbin/launchd\"]\n{USERLAND}"
        );
        let spec = Spec::parse(&good).expect("parses");
        assert_eq!(spec.user, vec!["/sbin/launchd", "/usr/lib/a.dylib"]);
        assert_eq!(spec.untrusted, vec!["/usr/lib/b.dylib"]);
        assert_eq!(spec.runtime, vec!["/sbin/launchd"]);
        let err = Spec::parse(&format!("runtime = [\"/usr/lib/dyld\"]\n{USERLAND}")).unwrap_err();
        assert!(err.contains("is not a program"), "{err}");
        for bad in [
            "user = [\"/bin/a\"]\nuntrusted = [\"/bin/a\"]\n",
            "user = [\"/bin/a\", \"/bin/a\"]\n",
        ] {
            let err = Spec::parse(&format!("{bad}{USERLAND}")).unwrap_err();
            assert!(err.contains("is named twice"), "{err}");
        }
        assert!(Spec::parse(&format!("untrusted = [\"bin/a\"]\n{USERLAND}")).is_err());
        let spec = Spec::parse(USERLAND).expect("parses");
        assert!(spec.user.is_empty() && spec.untrusted.is_empty());
    }

    #[test]
    fn entitlements_name_a_program_and_a_plist_in_the_tree() {
        let good = format!(
            "{USERLAND}[entitlements]\n\"/sbin/launchd\" = \"Tests/images/userland/en0.plist\"\n"
        );
        let spec = Spec::parse(&good).expect("parses");
        assert_eq!(
            spec.entitlements["/sbin/launchd"],
            "Tests/images/userland/en0.plist"
        );
        for bad in [
            "[entitlements]\n\"/tmp\" = \"Tests/images/userland/en0.plist\"\n",
            "[entitlements]\n\"/sbin/launchd\" = \"../en0.plist\"\n",
            "[entitlements]\n\"/sbin/launchd\" = \"/etc/passwd\"\n",
            "[entitlements]\n\"/sbin/launchd\" = \"\"\n",
        ] {
            assert!(
                Spec::parse(&format!("{USERLAND}{bad}")).is_err(),
                "{bad:?} must be refused"
            );
        }
    }

    #[test]
    fn data_files_name_a_component_and_build_it() {
        let text =
            format!("{USERLAND}[files]\n\"/usr/share/terminfo\" = \"ncurses:gen/terminfo\"\n");
        let spec = Spec::parse(&text).expect("parses");
        assert_eq!(
            spec.components(),
            vec!["dyld", "init", "ncurses"],
            "a component named only by a data file is built too"
        );
        assert_eq!(
            file_source("ncurses:gen/terminfo"),
            Some(("ncurses", "gen/terminfo"))
        );
        for bad in [
            "ncurses",
            "ncurses:",
            ":gen",
            "ncurses:../x",
            "a/b:x",
            "ncurses:/x",
        ] {
            let text = format!("{USERLAND}[files]\n\"/usr/share/terminfo\" = \"{bad}\"\n");
            let err = Spec::parse(&text).expect_err(bad);
            assert!(
                err.contains("E-SCHEMA") && err.contains("not '<component>:<relative path>'"),
                "{err}"
            );
        }
    }

    #[test]
    fn data_files_copy_a_tree_with_fixed_modes() {
        let dir = std::env::temp_dir().join(format!("forge-image-data-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("from/x")).unwrap();
        std::fs::write(dir.join("from/x/entry"), "data").unwrap();
        copy_data(&dir.join("from"), &dir.join("to")).unwrap();
        let copied = dir.join("to/x/entry");
        assert_eq!(std::fs::read_to_string(&copied).unwrap(), "data");
        let mode = std::fs::metadata(&copied).unwrap().permissions().mode() & 0o777;
        assert_eq!(mode, 0o644);
        let mode = std::fs::metadata(dir.join("to/x"))
            .unwrap()
            .permissions()
            .mode()
            & 0o777;
        assert_eq!(mode, 0o755);
        assert!(copy_data(&dir.join("absent"), &dir.join("to2")).is_err());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn what_cannot_be_an_image_is_refused() {
        for (from, to, why) in [
            ("\"Test\"", "\"\"", "volume is empty"),
            ("\"/sbin/launchd\" = \"init\"\n", "", "programs is empty"),
            ("/sbin/launchd", "sbin/launchd", "not an absolute path"),
            ("/sbin/launchd", "/sbin/../launchd", "not an absolute path"),
            (
                "/private/tmp\" =",
                "/private//tmp\" =",
                "not an absolute path",
            ),
            ("\"/tmp\" =", "\"/dev\" =", "named twice"),
            ("\"1777\"", "\"1787\"", "not octal"),
            ("\"1777\"", "\"17777\"", "not octal"),
            ("compress", "kernel = \"xnu\"\ncompress", "unknown field"),
        ] {
            let text = USERLAND.replacen(from, to, 1);
            assert_ne!(text, USERLAND, "{from}");
            let err = Spec::parse(&text).expect_err(to);
            assert!(err.contains("E-SCHEMA") && err.contains(why), "{err}");
        }
    }

    #[test]
    fn the_volume_holds_what_its_programs_load() {
        let spec = Spec::parse(USERLAND).unwrap();
        let programs = BTreeMap::from([(String::from("/sbin/launchd"), source("init"))]);
        let provided = |names: &[(&str, &str)]| -> BTreeMap<String, Source> {
            names
                .iter()
                .map(|(path, component)| (path.to_string(), source(component)))
                .collect()
        };
        // init loads System, which loads itself in a circle with Kernel.
        let loads = |file: &Path| {
            Ok(match file.to_str().unwrap() {
                "init" => vec![
                    load_of("/usr/lib/dyld", false),
                    load_of("/usr/lib/System", false),
                    load_of("/usr/lib/absent", true),
                ],
                "System" => vec![load_of("/usr/lib/Kernel", false)],
                "Kernel" => vec![load_of("/usr/lib/System", false)],
                _ => vec![],
            })
        };
        let all = provided(&[
            ("/usr/lib/dyld", "dyld"),
            ("/usr/lib/System", "System"),
            ("/usr/lib/Kernel", "Kernel"),
            ("/usr/lib/other", "other"),
        ]);
        let files = select(&spec, &all, &programs, &loads).expect("complete");
        assert_eq!(
            files.keys().collect::<Vec<_>>(),
            [
                "/sbin/launchd",
                "/usr/lib/Kernel",
                "/usr/lib/System",
                "/usr/lib/dyld"
            ]
        );
        let some = provided(&[("/usr/lib/dyld", "dyld"), ("/usr/lib/System", "System")]);
        let err = select(&spec, &some, &programs, &loads).unwrap_err();
        assert!(
            err.contains("E-IMAGE: /usr/lib/System loads /usr/lib/Kernel"),
            "{err}"
        );
    }

    #[test]
    fn a_run_writes_over_nothing() {
        let dir = std::env::temp_dir().join(format!("forge-image-{}", std::process::id()));
        let first = new_directory(&dir, "userland").unwrap();
        let second = new_directory(&dir, "userland").unwrap();
        assert!(first.ends_with("images/userland-1") && second.ends_with("images/userland-2"));
        directory(&dir, "/private/var/tmp").unwrap();
        directory(&dir, "/private/var").unwrap();
        std::fs::write(dir.join("private/file"), "").unwrap();
        assert!(directory(&dir, "/private/file").is_err());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn every_image_of_the_tree_says_which_system_it_is() {
        let tree = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let mut seen = 0;
        for base in ["Tests/images", "Images"] {
            let Ok(entries) = std::fs::read_dir(tree.join(base)) else {
                continue;
            };
            for entry in entries {
                let name = entry.unwrap().file_name().into_string().unwrap();
                if !tree.join(base).join(&name).join("image.toml").is_file() {
                    continue;
                }
                let spec = load(&tree, &name).expect("parses");
                assert_eq!(
                    spec.files
                        .get("/System/Library/CoreServices/SystemVersion.plist")
                        .map(String::as_str),
                    Some("SystemVersion:gen/SystemVersion.plist"),
                    "{base}/{name}/image.toml"
                );
                seen += 1;
            }
        }
        assert!(seen > 0, "no image in the tree");
    }

    #[test]
    fn a_missing_image_is_reported() {
        let err = load(&std::env::temp_dir(), "nope").unwrap_err();
        assert!(err.contains("E-IMAGE"), "{err}");
        let err = load(&std::env::temp_dir(), "../nope").unwrap_err();
        assert!(err.contains("E-USAGE"), "{err}");
    }
}
