// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge census`: what Mach-O programs built elsewhere need from the system,
//! and how much of it this tree provides (ADR-1090).
//!
//! ```text
//! forge census [--sysroot <dir>] [--map <prefix>=<dir>]... [--imports all|missing]
//!              [--json] <file>...
//! ```
//!
//! Each file is read as it is (`census_read.rs`), thin or universal. With
//! `--sysroot`, a root directory laid out as the system is installed
//! (`usr/lib/libSystem.B.dylib` and so on), every dependency is looked up under
//! its exact install name and every imported symbol in the export trie of the
//! library it binds to, through re-exports, as dyld resolves them. Without it,
//! the manifests say which install names the tree builds and at which version;
//! symbols are then not checked.
//!
//! `--map` says where an install-name prefix lives on this host, for libraries
//! a package brings along (`--map @@HOMEBREW_PREFIX@@=<dir>`); a prefix is
//! whole path components, and may be one file's full name. `@rpath`,
//! `@loader_path` and `@executable_path` are expanded from the file's own place.
//!
//! A library found that way is part of the program, so it is examined as well,
//! in the order found, after the files named.
//!
//! The output is Markdown: a summary, the libraries and symbols missing over
//! the whole set, ranked by how many files need them, and one section per
//! file and architecture. `--json` prints the same facts for a program to read.

use crate::census_read::{self, Dylib, Image, Import, LoadKind, Source, Version};
use serde::Serialize;
use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Component, Path, PathBuf};
use std::rc::Rc;

/// Install-name prefixes macOS keeps only in the dyld shared cache: no file
/// is at these paths on a Mac.
const CACHE_PREFIXES: [&str; 3] = ["/usr/lib/", "/System/Library/", "/System/iOSSupport/"];

/// A chain of symbolic links or re-exports longer than this is a loop.
const MAX_HOPS: usize = 40;

struct Options {
    sysroot: Option<PathBuf>,
    maps: Vec<(String, PathBuf)>,
    all_imports: bool,
    json: bool,
    files: Vec<PathBuf>,
}

fn parse(args: &[String]) -> Result<Options, String> {
    const USAGE: &str = "usage: forge census [--sysroot <dir>] [--map <prefix>=<dir>]... [--imports all|missing] [--json] <file>...";
    let mut options = Options {
        sysroot: None,
        maps: Vec::new(),
        all_imports: true,
        json: false,
        files: Vec::new(),
    };
    let mut rest = args.iter();
    while let Some(arg) = rest.next() {
        match arg.as_str() {
            "--sysroot" => {
                let dir = PathBuf::from(rest.next().ok_or(USAGE)?);
                if !dir.is_dir() {
                    return Err(format!(
                        "error: forge census: --sysroot {} is not a directory",
                        dir.display()
                    ));
                }
                options.sysroot = Some(dir);
            }
            "--map" => {
                let (prefix, dir) = rest
                    .next()
                    .and_then(|pair| pair.split_once('='))
                    .filter(|(prefix, dir)| !prefix.is_empty() && !dir.is_empty())
                    .ok_or(USAGE)?;
                options.maps.push((prefix.to_string(), PathBuf::from(dir)));
            }
            "--imports" => match rest.next().map(String::as_str) {
                Some("all") => options.all_imports = true,
                Some("missing") => options.all_imports = false,
                _ => return Err(USAGE.to_string()),
            },
            "--json" => options.json = true,
            flag if flag.starts_with("--") => return Err(USAGE.to_string()),
            file => options.files.push(PathBuf::from(file)),
        }
    }
    if options.files.is_empty() {
        return Err(USAGE.to_string());
    }
    // The longest prefix decides, so a map of a subdirectory wins over its parent.
    options
        .maps
        .sort_by(|a, b| b.0.len().cmp(&a.0.len()).then(a.0.cmp(&b.0)));
    Ok(options)
}

/// A library file found on this host, with every architecture it holds.
struct Node {
    /// Where the file is, for `@loader_path` in its own load commands.
    host: PathBuf,
    images: Vec<Image>,
}

impl Node {
    /// The slice a client of `arch` loads: its own architecture, or for an
    /// `arm64e` or `x86_64h` client the plain one of the same CPU.
    fn image(&self, arch: &str) -> Option<&Image> {
        let family = |name: &str| {
            match name {
                "x86_64h" => "x86_64",
                "arm64e" => "arm64",
                _ => "",
            }
            .to_string()
        };
        self.images
            .iter()
            .find(|image| image.arch == arch)
            .or_else(|| {
                self.images
                    .iter()
                    .find(|image| image.arch == family(arch) || family(&image.arch) == arch)
            })
    }
}

/// What the tree declares when no built root is given: install name to
/// current version.
type Declared = BTreeMap<String, String>;

struct Tree<'a> {
    options: &'a Options,
    declared: Declared,
    /// Host path to the library read from it; `None` for a file that is not a
    /// readable Mach-O, with the reason kept for the report.
    nodes: RefCell<BTreeMap<PathBuf, Option<Rc<Node>>>>,
    unreadable: RefCell<BTreeMap<PathBuf, String>>,
}

/// Where a dependency's install name leads on this host.
enum Place {
    /// A file under `--sysroot`.
    Sysroot(PathBuf),
    /// A file beside the inputs: a `--map` directory, or a path expanded from
    /// `@rpath`, `@loader_path` or `@executable_path`.
    Beside(Vec<PathBuf>),
    /// An absolute name and no root to look in.
    Nowhere,
}

impl<'a> Tree<'a> {
    fn place(&self, name: &str, client: &Path, rpaths: &[String]) -> Place {
        let here = client.parent().unwrap_or(Path::new("."));
        let own = |rest: &str| here.join(rest.trim_start_matches('/'));
        if let Some(rest) = name
            .strip_prefix("@loader_path")
            .or_else(|| name.strip_prefix("@executable_path"))
        {
            return Place::Beside(vec![own(rest)]);
        }
        if let Some(rest) = name.strip_prefix("@rpath") {
            let mut candidates = Vec::new();
            for rpath in rpaths {
                match self.place(rpath, client, &[]) {
                    Place::Beside(dirs) => {
                        candidates.extend(dirs.iter().map(|d| d.join(rest.trim_start_matches('/'))))
                    }
                    Place::Sysroot(dir) => candidates.push(dir.join(rest.trim_start_matches('/'))),
                    Place::Nowhere => {}
                }
            }
            return Place::Beside(candidates);
        }
        for (prefix, dir) in &self.options.maps {
            // A prefix is whole path components: `/opt/z` does not map `/opt/zlib`.
            match name.strip_prefix(prefix.as_str()) {
                Some("") => return Place::Beside(vec![dir.clone()]),
                Some(rest) if rest.starts_with('/') || prefix.ends_with('/') => {
                    return Place::Beside(vec![dir.join(rest.trim_start_matches('/'))]);
                }
                _ => {}
            }
        }
        match &self.options.sysroot {
            Some(root) => Place::Sysroot(root.join(name.trim_start_matches('/'))),
            None => Place::Nowhere,
        }
    }

    /// The file at `path` inside the root, following symbolic links as the
    /// installed system would: an absolute link target starts at the root again.
    fn in_root(root: &Path, path: &Path) -> Option<PathBuf> {
        // Owned parts, last first: a link's target is pushed on top.
        let parts = |path: &Path| -> Vec<PathBuf> {
            path.components()
                .rev()
                .map(|part| PathBuf::from(part.as_os_str()))
                .collect()
        };
        let mut pending = parts(path.strip_prefix(root).ok()?);
        let mut at = root.to_path_buf();
        let mut hops = 0usize;
        while let Some(part) = pending.pop() {
            match part.components().next() {
                Some(Component::Normal(name)) => at.push(name),
                Some(Component::ParentDir) => {
                    if at != root {
                        at.pop();
                    }
                    continue;
                }
                Some(Component::RootDir | Component::Prefix(_)) => {
                    at = root.to_path_buf();
                    continue;
                }
                Some(Component::CurDir) | None => continue,
            }
            let meta = std::fs::symlink_metadata(&at).ok()?;
            if meta.file_type().is_symlink() {
                hops += 1;
                if hops > MAX_HOPS {
                    return None;
                }
                let target = std::fs::read_link(&at).ok()?;
                at.pop();
                pending.extend(parts(&target));
            }
        }
        at.is_file().then_some(at)
    }

    fn node(&self, host: &Path) -> Option<Rc<Node>> {
        if let Some(known) = self.nodes.borrow().get(host) {
            return known.clone();
        }
        let read = std::fs::read(host)
            .map_err(|e| e.to_string())
            .and_then(|data| census_read::read(&data));
        let node = match read {
            Ok(images) => Some(Rc::new(Node {
                host: host.to_path_buf(),
                images,
            })),
            Err(why) => {
                self.unreadable.borrow_mut().insert(host.to_path_buf(), why);
                None
            }
        };
        self.nodes
            .borrow_mut()
            .insert(host.to_path_buf(), node.clone());
        node
    }

    /// The library a dependency names, if a file for it is found.
    fn find(&self, name: &str, client: &Path, rpaths: &[String]) -> Found {
        match self.place(name, client, rpaths) {
            Place::Sysroot(path) => {
                let root = self.options.sysroot.as_deref().unwrap_or(Path::new("/"));
                match Self::in_root(root, &path).and_then(|file| self.node(&file)) {
                    Some(node) => Found::File(node, Origin::Tree),
                    None => Found::Absent,
                }
            }
            // The real path, as dyld takes `@loader_path` from the real path of
            // the loader; shown from the working directory when it is below it.
            Place::Beside(candidates) => candidates
                .iter()
                .filter_map(|path| std::fs::canonicalize(path).ok())
                .filter(|path| path.is_file())
                .map(|path| {
                    std::env::current_dir()
                        .ok()
                        .and_then(|cwd| path.strip_prefix(cwd).ok().map(Path::to_path_buf))
                        .unwrap_or(path)
                })
                .find_map(|path| self.node(&path))
                .map_or(Found::Absent, |node| Found::File(node, Origin::Package)),
            Place::Nowhere => match self.declared.get(name) {
                Some(version) => Found::Declared(version.clone()),
                None if self.declared.is_empty() => Found::Unchecked,
                None => Found::Absent,
            },
        }
    }

    /// The install name of the library that defines `symbol` for a client that
    /// binds it to `node`: the node itself, or a library it re-exports, by a
    /// re-export entry of its trie or an `LC_REEXPORT_DYLIB`.
    fn definer(&self, node: &Node, arch: &str, symbol: &str, hops: usize) -> Option<String> {
        if hops > MAX_HOPS {
            return None;
        }
        let image = node.image(arch)?;
        let own = image
            .exports
            .binary_search_by(|export| export.name.as_str().cmp(symbol))
            .ok()
            .map(|index| &image.exports[index]);
        let follow = |dylib: &Dylib, name: &str| -> Option<String> {
            match self.find(&dylib.name, &node.host, &image.rpaths) {
                Found::File(next, _) => self.definer(&next, arch, name, hops + 1),
                _ => None,
            }
        };
        if let Some(export) = own {
            return match &export.reexport {
                None => Some(
                    image
                        .id
                        .as_ref()
                        .map_or_else(|| node.host.display().to_string(), |id| id.name.clone()),
                ),
                Some((ordinal, name)) => image
                    .dylibs
                    .get((*ordinal as usize).checked_sub(1)?)
                    .and_then(|dylib| follow(dylib, name)),
            };
        }
        image
            .dylibs
            .iter()
            .filter(|dylib| dylib.kind == LoadKind::Reexport)
            .find_map(|dylib| follow(dylib, symbol))
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Origin {
    Tree,
    Package,
}

enum Found {
    File(Rc<Node>, Origin),
    /// Named by a manifest; no built file was given to read.
    Declared(String),
    Absent,
    /// Nothing to compare with.
    Unchecked,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
enum LibraryState {
    /// A file under the sysroot has this install name.
    Present,
    /// The package brings it along.
    Package,
    /// A manifest builds this install name; the built file was not read.
    Declared,
    /// The file is there and holds no slice for this architecture.
    WrongArchitecture,
    Missing,
    NotChecked,
}

impl LibraryState {
    fn text(self) -> &'static str {
        match self {
            LibraryState::Present => "present",
            LibraryState::Package => "in the package",
            LibraryState::Declared => "declared by a manifest",
            LibraryState::WrongArchitecture => "no slice for this architecture",
            LibraryState::Missing => "**missing**",
            LibraryState::NotChecked => "not checked",
        }
    }

    fn lacking(self) -> bool {
        matches!(
            self,
            LibraryState::Missing | LibraryState::WrongArchitecture
        )
    }
}

#[derive(Debug, Clone, Serialize)]
struct LibraryRow {
    ordinal: u32,
    #[serde(flatten)]
    wanted: Dylib,
    state: LibraryState,
    /// The versions of the file found, or the version a manifest declares.
    found_current: Option<String>,
    found_compatibility: Option<String>,
    /// The file found is older than the compatibility version the client was
    /// linked against.
    too_old: bool,
    /// On macOS this install name exists only in the dyld shared cache.
    cache_path: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "kebab-case")]
enum SymbolState {
    /// Exported by the library with this install name.
    Exported(String),
    Missing,
    /// The library it binds to is missing, so nothing could be looked up.
    LibraryMissing,
    /// Bound to the image itself or the main executable.
    Internal,
    /// A weak or flat lookup that no library answers: the image's own
    /// definition, if it has one, is used.
    NoLibraryDefines,
    NotChecked,
}

#[derive(Debug, Clone, Serialize)]
struct ImportRow {
    name: String,
    /// The install name it binds to, or the kind of lookup.
    library: String,
    weak: bool,
    state: SymbolState,
}

#[derive(Debug, Serialize)]
struct Binary {
    path: String,
    #[serde(flatten)]
    image: Image,
    header_flags: Vec<&'static str>,
    libraries: Vec<LibraryRow>,
    imports: Vec<ImportRow>,
    trap_names: Vec<String>,
}

#[derive(Debug, Serialize)]
struct RankedLibrary {
    name: String,
    /// `path (arch)` of each image that loads it.
    needed_by: Vec<String>,
    /// How many of those only load it weakly.
    weak: usize,
    /// Distinct symbols the set binds to it.
    symbols: usize,
}

#[derive(Debug, Serialize)]
struct RankedSymbol {
    name: String,
    library: String,
    needed_by: Vec<String>,
    /// Every image that needs it marks it `weak_import`.
    weak: bool,
}

#[derive(Debug, Serialize)]
struct Report {
    compared_with: String,
    binaries: Vec<Binary>,
    missing_libraries: Vec<RankedLibrary>,
    missing_symbols: Vec<RankedSymbol>,
    unreadable: BTreeMap<String, String>,
}

fn header_flags(flags: u32) -> Vec<&'static str> {
    const NAMES: [(u32, &str); 12] = [
        (0x1, "NOUNDEFS"),
        (0x4, "DYLDLINK"),
        (0x80, "TWOLEVEL"),
        (0x100, "FORCE_FLAT"),
        (0x8000, "WEAK_DEFINES"),
        (0x1_0000, "BINDS_TO_WEAK"),
        (0x10_0000, "NO_REEXPORTED_DYLIBS"),
        (0x20_0000, "PIE"),
        (0x80_0000, "HAS_TLV_DESCRIPTORS"),
        (0x100_0000, "NO_HEAP_EXECUTION"),
        (0x200_0000, "APP_EXTENSION_SAFE"),
        (0x8000_0000, "DYLIB_IN_CACHE"),
    ];
    NAMES
        .iter()
        .filter(|(bit, _)| flags & bit != 0)
        .map(|(_, name)| *name)
        .collect()
}

/// Number to name for the BSD calls, from xnu's `syscalls.master` in the tree.
fn syscall_names(tree: &Path) -> BTreeMap<i64, String> {
    let mut names = BTreeMap::new();
    let Ok(master) = std::fs::read_to_string(tree.join("Kernel/xnu/bsd/kern/syscalls.master"))
    else {
        return names;
    };
    for line in master.lines() {
        let Some(number) = line
            .split_ascii_whitespace()
            .next()
            .and_then(|n| n.parse::<i64>().ok())
        else {
            continue;
        };
        let name = line
            .find('{')
            .and_then(|open| {
                line[open..]
                    .find('(')
                    .map(|paren| &line[open + 1..open + paren])
            })
            .and_then(|proto| proto.split_ascii_whitespace().last())
            .map(|name| name.trim_start_matches('*'))
            .unwrap_or("");
        let name = name.strip_prefix("sys_").unwrap_or(name);
        if !name.is_empty() && !name.contains("nosys") {
            names.entry(number).or_insert_with(|| name.to_string());
        }
    }
    names
}

/// One image against the tree. Every library found beside the inputs, not in
/// the tree, is added to `brought` with the architecture that loads it.
fn examine(
    tree: &Tree,
    path: &Path,
    image: Image,
    names: &BTreeMap<i64, String>,
    brought: &mut Vec<(PathBuf, String)>,
) -> Binary {
    let mut libraries = Vec::new();
    let mut found: Vec<Found> = Vec::new();
    for (index, wanted) in image.dylibs.iter().enumerate() {
        let hit = tree.find(&wanted.name, path, &image.rpaths);
        let mut row = LibraryRow {
            ordinal: index as u32 + 1,
            wanted: wanted.clone(),
            state: LibraryState::NotChecked,
            found_current: None,
            found_compatibility: None,
            too_old: false,
            cache_path: CACHE_PREFIXES.iter().any(|p| wanted.name.starts_with(p)),
        };
        match &hit {
            Found::File(node, origin) => match node.image(&image.arch) {
                Some(slice) => {
                    row.state = match origin {
                        Origin::Tree => LibraryState::Present,
                        Origin::Package => {
                            brought.push((node.host.clone(), image.arch.clone()));
                            LibraryState::Package
                        }
                    };
                    if let Some(id) = &slice.id {
                        row.found_current = Some(id.current.to_string());
                        row.found_compatibility = Some(id.compatibility.to_string());
                        row.too_old = id.current < wanted.compatibility;
                    }
                }
                None => row.state = LibraryState::WrongArchitecture,
            },
            Found::Declared(version) => {
                row.state = LibraryState::Declared;
                row.found_current = Some(version.clone());
                row.too_old = parse_version(version).is_some_and(|v| v < wanted.compatibility);
            }
            Found::Absent => row.state = LibraryState::Missing,
            Found::Unchecked => {}
        }
        libraries.push(row);
        found.push(hit);
    }

    // What one dependency answers for a symbol: the definer, or why not.
    let ask = |index: usize, symbol: &str| -> SymbolState {
        match &found[index] {
            Found::File(node, _) if node.image(&image.arch).is_some() => {
                match tree.definer(node, &image.arch, symbol, 0) {
                    Some(by) => SymbolState::Exported(by),
                    None => SymbolState::Missing,
                }
            }
            Found::File(..) | Found::Absent => SymbolState::LibraryMissing,
            Found::Declared(..) | Found::Unchecked => SymbolState::NotChecked,
        }
    };
    let mut imports = Vec::new();
    for Import { name, source, weak } in &image.imports {
        let (library, state) = match source {
            Source::Ordinal(ordinal) => match image.dylibs.get(*ordinal as usize - 1) {
                Some(dylib) => (dylib.name.clone(), ask(*ordinal as usize - 1, name)),
                None => (
                    format!("ordinal {ordinal} (no such library)"),
                    SymbolState::Missing,
                ),
            },
            Source::This => (String::from("(this image)"), SymbolState::Internal),
            Source::MainExecutable => (String::from("(main executable)"), SymbolState::Internal),
            Source::FlatLookup | Source::WeakLookup => {
                let states: Vec<SymbolState> =
                    (0..found.len()).map(|index| ask(index, name)).collect();
                let state = states
                    .iter()
                    .find(|state| matches!(state, SymbolState::Exported(_)))
                    .cloned()
                    .unwrap_or_else(|| {
                        if states.contains(&SymbolState::NotChecked) {
                            SymbolState::NotChecked
                        } else if *source == Source::WeakLookup {
                            SymbolState::NoLibraryDefines
                        } else if states.contains(&SymbolState::LibraryMissing) {
                            SymbolState::LibraryMissing
                        } else {
                            SymbolState::Missing
                        }
                    });
                let label = if *source == Source::WeakLookup {
                    "(weak lookup)"
                } else {
                    "(flat lookup)"
                };
                (String::from(label), state)
            }
        };
        imports.push(ImportRow {
            name: name.clone(),
            library,
            weak: *weak,
            state,
        });
    }
    let trap_names = image
        .traps
        .shown
        .iter()
        .map(|trap| match (trap.class, names.get(&trap.number)) {
            ("unix", Some(name)) => format!("unix {} ({name})", trap.number),
            _ => format!("{} {}", trap.class, trap.number),
        })
        .collect();
    Binary {
        path: path.display().to_string(),
        header_flags: header_flags(image.flags),
        image,
        libraries,
        imports,
        trap_names,
    }
}

fn parse_version(text: &str) -> Option<Version> {
    let mut parts = text.split('.').map(|part| part.parse::<u32>().ok());
    let major = parts.next()??;
    let minor = parts.next().unwrap_or(Some(0))?;
    let patch = parts.next().unwrap_or(Some(0))?;
    (major <= 0xffff && minor <= 0xff && patch <= 0xff && parts.next().is_none())
        .then_some(Version((major << 16) | (minor << 8) | patch))
}

/// The missing libraries and symbols of the whole set, most needed first.
fn rank(binaries: &[Binary]) -> (Vec<RankedLibrary>, Vec<RankedSymbol>) {
    let mut libraries: BTreeMap<&str, (BTreeSet<String>, usize, BTreeSet<&str>)> = BTreeMap::new();
    let mut symbols: BTreeMap<(&str, &str), (BTreeSet<String>, bool)> = BTreeMap::new();
    for binary in binaries {
        let who = format!("{} ({})", binary.path, binary.image.arch);
        for row in binary.libraries.iter().filter(|row| row.state.lacking()) {
            let entry = libraries.entry(row.wanted.name.as_str()).or_default();
            if entry.0.insert(who.clone()) && row.wanted.kind == LoadKind::Weak {
                entry.1 += 1;
            }
        }
        for import in &binary.imports {
            match import.state {
                SymbolState::Missing => {
                    let entry = symbols
                        .entry((import.library.as_str(), import.name.as_str()))
                        .or_insert_with(|| (BTreeSet::new(), true));
                    entry.0.insert(who.clone());
                    entry.1 &= import.weak;
                }
                SymbolState::LibraryMissing => {
                    if let Some(entry) = libraries.get_mut(import.library.as_str()) {
                        entry.2.insert(import.name.as_str());
                    }
                }
                _ => {}
            }
        }
    }
    let mut ranked_libraries: Vec<RankedLibrary> = libraries
        .into_iter()
        .map(|(name, (needed_by, weak, symbols))| RankedLibrary {
            name: name.to_string(),
            needed_by: needed_by.into_iter().collect(),
            weak,
            symbols: symbols.len(),
        })
        .collect();
    // An image does not start without a library it loads plainly, so those
    // loads rank before weak ones.
    ranked_libraries.sort_by(|a, b| {
        (b.needed_by.len() - b.weak)
            .cmp(&(a.needed_by.len() - a.weak))
            .then(b.needed_by.len().cmp(&a.needed_by.len()))
            .then(b.symbols.cmp(&a.symbols))
            .then(a.name.cmp(&b.name))
    });
    let mut ranked_symbols: Vec<RankedSymbol> = symbols
        .into_iter()
        .map(|((library, name), (needed_by, weak))| RankedSymbol {
            name: name.to_string(),
            library: library.to_string(),
            needed_by: needed_by.into_iter().collect(),
            weak,
        })
        .collect();
    ranked_symbols.sort_by(|a, b| {
        b.needed_by
            .len()
            .cmp(&a.needed_by.len())
            .then(a.library.cmp(&b.library))
            .then(a.name.cmp(&b.name))
    });
    (ranked_libraries, ranked_symbols)
}

/// A table cell: a pipe would end it, a backtick would end its code span.
fn cell(text: &str) -> String {
    text.replace('|', "\\|").replace('`', "'")
}

fn code(text: &str) -> String {
    format!("`{}`", cell(text))
}

fn markdown(report: &Report, all_imports: bool) -> String {
    use std::fmt::Write;
    let mut out = String::new();
    let w = &mut out;
    let _ = writeln!(w, "# Census\n");
    let _ = writeln!(w, "Compared with: {}.\n", report.compared_with);
    let _ = writeln!(w, "## Summary\n");
    let _ = writeln!(
        w,
        "| file | architecture | built for | libraries | missing | imports | missing | not checked | signature |"
    );
    let _ = writeln!(w, "|---|---|---|---:|---:|---:|---:|---:|---|");
    for binary in &report.binaries {
        let built = binary.image.build.first().map_or_else(
            || String::from("not said"),
            |b| format!("{} {}", b.platform, b.minos),
        );
        let lacking = binary
            .libraries
            .iter()
            .filter(|r| r.state.lacking())
            .count();
        let missing = binary
            .imports
            .iter()
            .filter(|i| matches!(i.state, SymbolState::Missing | SymbolState::LibraryMissing))
            .count();
        let unchecked = binary
            .imports
            .iter()
            .filter(|i| i.state == SymbolState::NotChecked)
            .count();
        let kind = binary.image.signature.text();
        let _ = writeln!(
            w,
            "| {} | {} | {built} | {} | {lacking} | {} | {missing} | {unchecked} | {} |",
            code(&binary.path),
            binary.image.arch,
            binary.libraries.len(),
            binary.imports.len(),
            cell(kind.split(", identifier").next().unwrap_or(&kind)),
        );
    }

    let _ = writeln!(w, "\n## Missing libraries, by how many images load them\n");
    if report.missing_libraries.is_empty() {
        let _ = writeln!(w, "None.");
    } else {
        let _ = writeln!(
            w,
            "| rank | install name | images | of them weak | symbols bound |"
        );
        let _ = writeln!(w, "|---:|---|---:|---:|---:|");
        for (rank, library) in report.missing_libraries.iter().enumerate() {
            let _ = writeln!(
                w,
                "| {} | {} | {} | {} | {} |",
                rank + 1,
                code(&library.name),
                library.needed_by.len(),
                library.weak,
                library.symbols
            );
        }
    }
    let _ = writeln!(w, "\n## Missing symbols, by how many images bind them\n");
    if report.missing_symbols.is_empty() {
        let _ = writeln!(w, "None.");
    } else {
        let _ = writeln!(w, "| rank | symbol | library | images | weak import |");
        let _ = writeln!(w, "|---:|---|---|---:|---|");
        for (rank, symbol) in report.missing_symbols.iter().enumerate() {
            let _ = writeln!(
                w,
                "| {} | {} | {} | {} | {} |",
                rank + 1,
                code(&symbol.name),
                code(&symbol.library),
                symbol.needed_by.len(),
                if symbol.weak { "yes" } else { "no" }
            );
        }
    }
    if !report.unreadable.is_empty() {
        let _ = writeln!(w, "\n## Files found and not read\n");
        for (path, why) in &report.unreadable {
            let _ = writeln!(w, "- {}: {}", code(path), cell(why));
        }
    }

    for binary in &report.binaries {
        let image = &binary.image;
        let _ = writeln!(w, "\n## {} ({})\n", code(&binary.path), image.arch);
        let _ = writeln!(w, "| fact | value |");
        let _ = writeln!(w, "|---|---|");
        let mut fact = |name: &str, value: String| {
            let _ = writeln!(w, "| {name} | {} |", cell(&value));
        };
        fact("file type", image.filetype.clone());
        fact(
            "header flags",
            format!("{:#x} ({})", image.flags, binary.header_flags.join(", ")),
        );
        for build in &image.build {
            fact(
                if build.legacy {
                    "LC_VERSION_MIN_MACOSX"
                } else {
                    "LC_BUILD_VERSION"
                },
                format!(
                    "{}, minimum {}, SDK {}",
                    build.platform, build.minos, build.sdk
                ),
            );
        }
        if image.build.is_empty() {
            fact("LC_BUILD_VERSION", String::from("none"));
        }
        if let Some(id) = &image.id {
            fact(
                "install name",
                format!(
                    "{} (current {}, compatibility {})",
                    id.name, id.current, id.compatibility
                ),
            );
        }
        fact(
            "dynamic linker",
            image
                .dylinker
                .clone()
                .unwrap_or_else(|| String::from("none")),
        );
        fact("entry", image.entry.to_string());
        if !image.rpaths.is_empty() {
            fact("LC_RPATH", image.rpaths.join(", "));
        }
        fact("fixups", image.fixups.text());
        fact("code signature", image.signature.text());
        fact(
            "entitlements",
            match &image.signature.entitlements {
                None if image.signature.der_entitlements => String::from("DER only"),
                None => String::from("none"),
                Some(keys) if keys.is_empty() => String::from("an empty dictionary"),
                Some(keys) => keys.join(", "),
            },
        );
        if image.encrypted {
            fact(
                "encryption",
                String::from("encrypted (LC_ENCRYPTION_INFO_64)"),
            );
        }
        fact(
            "needs from the image format",
            if image.features.is_empty() {
                String::from("nothing beyond binding")
            } else {
                image.features.join(", ")
            },
        );
        let cached = binary.libraries.iter().filter(|r| r.cache_path).count();
        fact(
            "shared cache",
            format!(
                "{cached} of {} libraries have an install name macOS serves only from the dyld shared cache",
                binary.libraries.len()
            ),
        );
        fact(
            "system calls in its own code",
            match (binary.trap_names.is_empty(), image.traps.unknown) {
                (true, 0) => String::from("none: every call goes through a library"),
                (true, n) => format!("{n} trap instruction(s), number not a constant beside them"),
                (false, 0) => binary.trap_names.join(", "),
                (false, n) => format!(
                    "{}; and {n} trap instruction(s), number not a constant beside them",
                    binary.trap_names.join(", ")
                ),
            },
        );

        let _ = writeln!(w, "\n### Libraries\n");
        if binary.libraries.is_empty() {
            let _ = writeln!(w, "None.");
        } else {
            let _ = writeln!(
                w,
                "| # | how | install name | linked against (current, compatibility) | here | version here |"
            );
            let _ = writeln!(w, "|---:|---|---|---|---|---|");
            for row in &binary.libraries {
                let here = match (&row.found_current, &row.found_compatibility) {
                    (Some(current), Some(compatibility)) => format!("{current}, {compatibility}"),
                    (Some(current), None) => current.clone(),
                    _ => String::from("-"),
                };
                let _ = writeln!(
                    w,
                    "| {} | {} | {} | {}, {} | {} | {here}{} |",
                    row.ordinal,
                    row.wanted.kind.text(),
                    code(&row.wanted.name),
                    row.wanted.current,
                    row.wanted.compatibility,
                    row.state.text(),
                    if row.too_old {
                        " (**older than the compatibility version linked against**)"
                    } else {
                        ""
                    }
                );
            }
        }

        let shown: Vec<&ImportRow> = binary
            .imports
            .iter()
            .filter(|i| {
                all_imports || matches!(i.state, SymbolState::Missing | SymbolState::LibraryMissing)
            })
            .collect();
        let _ = writeln!(
            w,
            "\n### Imports ({}{})\n",
            binary.imports.len(),
            if all_imports {
                String::new()
            } else {
                format!(", {} missing shown", shown.len())
            }
        );
        if shown.is_empty() {
            let _ = writeln!(w, "None.");
            continue;
        }
        let _ = writeln!(w, "| symbol | binds to | weak import | here |");
        let _ = writeln!(w, "|---|---|---|---|");
        for import in shown {
            let here = match &import.state {
                SymbolState::Exported(by) if *by == import.library => String::from("exported"),
                SymbolState::Exported(by) => format!("exported by {}", code(by)),
                SymbolState::Missing => String::from("**missing**"),
                SymbolState::LibraryMissing => String::from("**library missing**"),
                SymbolState::Internal => String::from("internal"),
                SymbolState::NoLibraryDefines => String::from("no library defines it"),
                SymbolState::NotChecked => String::from("not checked"),
            };
            let _ = writeln!(
                w,
                "| {} | {} | {} | {here} |",
                code(&import.name),
                code(&import.library),
                if import.weak { "yes" } else { "no" }
            );
        }
    }
    out
}

pub fn run(tree_dir: &Path, args: &[String]) -> Result<(), String> {
    let options = parse(args)?;
    // The manifests are the fallback, and a tree that has none (a fixture, a
    // directory outside a checkout) simply declares nothing.
    let declared: Declared = if options.sysroot.is_some() {
        Declared::new()
    } else {
        crate::manifest::load_all(tree_dir)
            .map(|manifests| {
                manifests
                    .into_iter()
                    .filter(|(_, m)| !m.install_name.is_empty())
                    .map(|(_, m)| (m.install_name, m.current_version))
                    .collect()
            })
            .unwrap_or_default()
    };
    let compared_with = match (&options.sysroot, declared.is_empty()) {
        (Some(root), _) => format!("the libraries built under `{}`", root.display()),
        (None, false) => format!(
            "the {} install names the manifests declare (no built root given, so symbols are not checked)",
            declared.len()
        ),
        (None, true) => String::from("nothing (no built root and no manifests)"),
    };
    let tree = Tree {
        options: &options,
        declared,
        nodes: RefCell::new(BTreeMap::new()),
        unreadable: RefCell::new(BTreeMap::new()),
    };
    let names = syscall_names(tree_dir);
    let mut binaries: Vec<Binary> = Vec::new();
    let mut examined: BTreeSet<(PathBuf, String)> = BTreeSet::new();
    // A library the package brings is as much a part of the program as the
    // file named: it is examined too, for the architecture that loads it.
    let mut brought: Vec<(PathBuf, String)> = Vec::new();
    for path in &options.files {
        let data = std::fs::read(path)
            .map_err(|e| format!("error: forge census: read {}: {e}", path.display()))?;
        let images = census_read::read(&data)
            .map_err(|e| format!("error: E-FORMAT: {}: {e}", path.display()))?;
        for image in images {
            if examined.insert((path.clone(), image.arch.clone())) {
                binaries.push(examine(&tree, path, image, &names, &mut brought));
            }
        }
    }
    while let Some((path, arch)) = brought.pop() {
        let Some(node) = tree.node(&path) else {
            continue;
        };
        let Some(image) = node.image(&arch) else {
            continue;
        };
        if examined.insert((path.clone(), image.arch.clone())) {
            binaries.push(examine(&tree, &path, image.clone(), &names, &mut brought));
        }
    }
    let (missing_libraries, missing_symbols) = rank(&binaries);
    let report = Report {
        compared_with,
        binaries,
        missing_libraries,
        missing_symbols,
        unreadable: tree
            .unreadable
            .borrow()
            .iter()
            .map(|(path, why)| (path.display().to_string(), why.clone()))
            .collect(),
    };
    if options.json {
        let text = serde_json::to_string_pretty(&report)
            .map_err(|e| format!("error: forge census: {e}"))?;
        println!("{text}");
    } else {
        print!("{}", markdown(&report, options.all_imports));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn versions_parse_as_the_linker_packs_them() {
        assert_eq!(parse_version("1356.0.0"), Some(Version(1356 << 16)));
        assert_eq!(parse_version("1.2"), Some(Version(0x0001_0200)));
        assert_eq!(parse_version("7"), Some(Version(7 << 16)));
        assert_eq!(parse_version("1.2.3.4"), None);
        assert_eq!(parse_version("1.300"), None);
        assert_eq!(parse_version(""), None);
    }

    #[test]
    fn the_arguments_are_checked() {
        let args = |list: &[&str]| list.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert!(parse(&args(&[])).is_err());
        assert!(parse(&args(&["--imports", "some", "a"])).is_err());
        assert!(parse(&args(&["--map", "noequals", "a"])).is_err());
        assert!(parse(&args(&["--frob", "a"])).is_err());
        let options = parse(&args(&[
            "--map",
            "/opt=/x",
            "--map",
            "/opt/deep=/y",
            "--imports",
            "missing",
            "--json",
            "a",
            "b",
        ]))
        .unwrap();
        assert_eq!(options.maps[0].0, "/opt/deep");
        assert!(!options.all_imports && options.json);
        assert_eq!(options.files.len(), 2);
    }

    #[test]
    fn a_pipe_or_backtick_cannot_break_a_table_cell() {
        assert_eq!(code("a|b`c"), "`a\\|b'c`");
    }
}
