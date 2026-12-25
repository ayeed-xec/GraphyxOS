// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use crate::manifest::Manifest;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

const MAX_SOURCE_BYTES: u64 = 4 * 1024 * 1024;
const MAX_WALK_DEPTH: usize = 32;
const SKIPPED_DIRS: &[&str] = &["build", "target"];
const HEADER_SUFFIXES: &[&str] = &["h", "hh", "hpp", "hxx"];
const HOST_INCLUDE_DIRS: &[&str] = &["/usr/include", "/usr/local/include"];
const SYSTEM_HEADER_ROOTS: &[&str] = &[
    "linux",
    "asm",
    "asm-generic",
    "bits",
    "sys",
    "net",
    "netinet",
    "arpa",
    "gnu",
    "machine",
    "x86_64-linux-gnu",
    "aarch64-linux-gnu",
    "i386-linux-gnu",
];
/// Headers that belong to the build host's C library. The freestanding ones
/// (stddef.h, stdint.h, stdbool.h, stdarg.h, float.h, limits.h) are not here:
/// the compiler provides them for any target, kernel targets included, and
/// corecrypto's public headers legitimately need the fixed-width types.
const SYSTEM_HEADERS: &[&str] = &[
    "assert.h",
    "ctype.h",
    "dirent.h",
    "dlfcn.h",
    "errno.h",
    "fcntl.h",
    "inttypes.h",
    "locale.h",
    "math.h",
    "pthread.h",
    "sched.h",
    "semaphore.h",
    "setjmp.h",
    "signal.h",
    "stdio.h",
    "stdlib.h",
    "string.h",
    "strings.h",
    "time.h",
    "unistd.h",
    "wchar.h",
    "wctype.h",
];

struct View {
    name: String,
    internal: BTreeSet<String>,
    headers: Vec<String>,
    exported: Vec<String>,
    /// What the component stages through its install list, by sysroot path.
    /// It counts only for a component that declares this one: a generic name
    /// such as `errno.h` is staged by more than one, so it says nothing about
    /// whose a stray include is.
    staged: Vec<String>,
}

#[derive(Debug, PartialEq, Eq)]
enum Origin {
    Allowed,
    Undeclared(String),
    Host,
    Unknown,
}

pub fn check(
    tree: &Path,
    manifests: &BTreeMap<String, Manifest>,
    selected: &[String],
) -> Result<(), String> {
    let views = views(tree, manifests);
    for name in selected {
        let (Some(manifest), Some(view)) = (manifests.get(name), views.get(name)) else {
            continue;
        };
        for file in source_files(tree, manifest) {
            let Some(text) = read_text(&file) else {
                continue;
            };
            for include in parse_includes(&text) {
                match origin(&include, view, &views) {
                    Origin::Allowed | Origin::Unknown => {}
                    Origin::Undeclared(owner) => {
                        return Err(format!(
                            "error: E-UNDECLARED-DEP: {name}: {} includes <{include}> exported by '{owner}', which is not a declared dependency",
                            display(tree, &file)
                        ));
                    }
                    Origin::Host if manifest.is_host() => {}
                    // A component's own sources may use the platform's C
                    // library (XNU includes <string.h> in 77 kernel sources),
                    // but an exported header must not drag the build host's
                    // headers into a Darwin target.
                    Origin::Host if !file.to_str().map(is_header).unwrap_or(false) => {}
                    Origin::Host => {
                        return Err(format!(
                            "error: E-HOST-HEADER: {name}: {} includes <{include}>, which is a build-host header (Darwin targets see the sysroot only)",
                            display(tree, &file)
                        ));
                    }
                }
            }
        }
    }
    Ok(())
}

fn origin(include: &str, view: &View, views: &BTreeMap<String, View>) -> Origin {
    if include.starts_with('/') {
        return Origin::Host;
    }
    let Some(include) = normalize(include) else {
        return Origin::Unknown;
    };
    if view
        .headers
        .iter()
        .any(|header| matches_include(header, &include))
    {
        return Origin::Allowed;
    }
    for dep in &view.internal {
        if let Some(dep_view) = views.get(dep) {
            if dep_view
                .exported
                .iter()
                .chain(&dep_view.staged)
                .any(|header| matches_include(header, &include))
            {
                return Origin::Allowed;
            }
        }
    }
    for (name, other) in views {
        if name != &view.name
            && !view.internal.contains(name)
            && other
                .exported
                .iter()
                .any(|header| matches_include(header, &include))
        {
            return Origin::Undeclared(name.clone());
        }
    }
    if is_host_header(&include) {
        Origin::Host
    } else {
        Origin::Unknown
    }
}

fn views(tree: &Path, manifests: &BTreeMap<String, Manifest>) -> BTreeMap<String, View> {
    let mut views = BTreeMap::new();
    for (name, manifest) in manifests {
        let mut headers = Vec::new();
        for base in base_dirs(tree, manifest) {
            headers.extend(walk(&base).into_iter().filter(|path| is_header(path)));
        }
        headers.sort();
        headers.dedup();
        let mut exported = Vec::new();
        for pattern in &manifest.exports.headers {
            exported.extend(
                headers
                    .iter()
                    .filter(|header| glob(pattern, header))
                    .cloned(),
            );
        }
        exported.sort();
        exported.dedup();
        views.insert(
            name.clone(),
            View {
                name: name.clone(),
                internal: manifest.deps.internal.iter().cloned().collect(),
                headers,
                exported,
                staged: staged_headers(tree, manifest),
            },
        );
    }
    views
}

/// The headers a component stages through its install list, by the sysroot
/// path each lands on (`usr/include/sys/cdefs.h`), so an include of one
/// resolves to the component that stages it. A list that does not read or
/// parse adds nothing here; the build reports it.
fn staged_headers(tree: &Path, manifest: &Manifest) -> Vec<String> {
    if manifest.install_list.is_empty() {
        return Vec::new();
    }
    let Ok(text) = std::fs::read_to_string(tree.join(&manifest.install_list)) else {
        return Vec::new();
    };
    let Ok(rows) = crate::install::parse(&text, &manifest.install_list) else {
        return Vec::new();
    };
    let mut sources: Option<Vec<String>> = None;
    let mut staged = Vec::new();
    for row in rows {
        if row.generated || !row.from.contains(['*', '?']) {
            staged.push(row.to);
            continue;
        }
        let files = sources.get_or_insert_with(|| walk(&tree.join(&manifest.source_root)));
        staged.extend(
            files
                .iter()
                .filter(|file| glob(&row.from, file))
                .map(|file| crate::install::landing(&row.to, &row.from, file)),
        );
    }
    staged.retain(|path| is_header(path));
    staged.sort();
    staged
}

fn base_dirs(tree: &Path, manifest: &Manifest) -> Vec<PathBuf> {
    let component = tree.join(&manifest.dir);
    let mut dirs = vec![component.clone()];
    if !manifest.source_root.is_empty() {
        let source_root = tree.join(&manifest.source_root);
        if source_root != component {
            dirs.push(source_root);
        }
    }
    dirs
}

fn source_files(tree: &Path, manifest: &Manifest) -> Vec<PathBuf> {
    let base = tree.join(manifest.source_dir());
    walk(&base)
        .into_iter()
        .filter(|path| manifest.all_sources().any(|pattern| glob(pattern, path)))
        .map(|path| base.join(path))
        .collect()
}

fn walk(root: &Path) -> Vec<String> {
    let mut files = Vec::new();
    walk_dir(root, root, 0, &mut files);
    files
}

fn walk_dir(root: &Path, dir: &Path, depth: usize, files: &mut Vec<String>) {
    if depth > MAX_WALK_DEPTH {
        return;
    }
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let Ok(meta) = std::fs::symlink_metadata(&path) else {
            continue;
        };
        if meta.file_type().is_symlink() {
            continue;
        }
        let Some(name) = path.file_name().map(|name| name.to_string_lossy()) else {
            continue;
        };
        if meta.is_dir() {
            if name.starts_with('.') || SKIPPED_DIRS.contains(&name.as_ref()) {
                continue;
            }
            walk_dir(root, &path, depth + 1, files);
        } else if meta.is_file() && !name.starts_with('.') {
            if let Ok(relative) = path.strip_prefix(root) {
                if let Some(relative) = relative.to_str() {
                    files.push(relative.replace('\\', "/"));
                }
            }
        }
    }
}

fn read_text(path: &Path) -> Option<String> {
    let meta = std::fs::symlink_metadata(path).ok()?;
    if !meta.is_file() || meta.len() > MAX_SOURCE_BYTES {
        return None;
    }
    let bytes = std::fs::read(path).ok()?;
    Some(String::from_utf8_lossy(&bytes).into_owned())
}

pub(crate) fn is_header(path: &str) -> bool {
    Path::new(path)
        .extension()
        .and_then(|extension| extension.to_str())
        .is_some_and(|extension| HEADER_SUFFIXES.contains(&extension))
}

fn parse_includes(text: &str) -> Vec<String> {
    text.lines().filter_map(parse_include_line).collect()
}

fn parse_include_line(line: &str) -> Option<String> {
    let rest = line.trim_start().strip_prefix('#')?.trim_start();
    let rest = rest
        .strip_prefix("include")
        .or_else(|| rest.strip_prefix("import"))?;
    if !rest.starts_with([' ', '\t', '<', '"']) {
        return None;
    }
    let rest = rest.trim_start();
    let close = match rest.chars().next()? {
        '<' => '>',
        '"' => '"',
        _ => return None,
    };
    let end = rest[1..].find(close)?;
    let include = rest[1..1 + end].trim();
    if include.is_empty() {
        None
    } else {
        Some(include.to_string())
    }
}

fn normalize(include: &str) -> Option<String> {
    let mut parts: Vec<&str> = Vec::new();
    for part in include.split('/') {
        match part {
            "" | "." => {}
            ".." => {
                parts.pop()?;
            }
            part => parts.push(part),
        }
    }
    if parts.is_empty() {
        None
    } else {
        Some(parts.join("/"))
    }
}

fn matches_include(header: &str, include: &str) -> bool {
    header == include || header.ends_with(&format!("/{include}"))
}

/// Headers the C implementation must provide even when freestanding; a kernel
/// target's headers may include them, and they are not the build host's.
const FREESTANDING_HEADERS: &[&str] = &[
    "float.h",
    "limits.h",
    "stdarg.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
];

fn is_host_header(include: &str) -> bool {
    let first = include.split('/').next().unwrap_or("");
    if !include.contains('/') && FREESTANDING_HEADERS.contains(&include) {
        return false;
    }
    if include.contains('/') && SYSTEM_HEADER_ROOTS.contains(&first) {
        return true;
    }
    if !include.contains('/') && SYSTEM_HEADERS.contains(&include) {
        return true;
    }
    HOST_INCLUDE_DIRS
        .iter()
        .any(|dir| Path::new(dir).join(include).exists())
}

fn display(tree: &Path, path: &Path) -> String {
    path.strip_prefix(tree)
        .unwrap_or(path)
        .display()
        .to_string()
}

fn glob(pattern: &str, path: &str) -> bool {
    let pattern: Vec<&str> = pattern.split('/').filter(|seg| !seg.is_empty()).collect();
    let path: Vec<&str> = path.split('/').filter(|seg| !seg.is_empty()).collect();
    segments_match(&pattern, &path)
}

fn segments_match(pattern: &[&str], path: &[&str]) -> bool {
    match pattern.split_first() {
        None => path.is_empty(),
        Some((segment, rest)) if *segment == "**" => {
            (0..=path.len()).any(|n| segments_match(rest, &path[n..]))
        }
        Some((segment, rest)) if segment.starts_with("**") => {
            let tail = format!("*{}", &segment[2..]);
            (1..=path.len())
                .any(|n| wildcard(&tail, path[n - 1]) && segments_match(rest, &path[n..]))
        }
        Some((segment, rest)) => {
            !path.is_empty() && wildcard(segment, path[0]) && segments_match(rest, &path[1..])
        }
    }
}

fn wildcard(pattern: &str, text: &str) -> bool {
    let (pattern, text) = (pattern.as_bytes(), text.as_bytes());
    let (mut pi, mut ti) = (0usize, 0usize);
    let (mut star, mut mark) = (None, 0usize);
    while ti < text.len() {
        if pi < pattern.len() && (pattern[pi] == b'?' || pattern[pi] == text[ti]) {
            pi += 1;
            ti += 1;
        } else if pi < pattern.len() && pattern[pi] == b'*' {
            star = Some(pi);
            pi += 1;
            mark = ti;
        } else if let Some(position) = star {
            pi = position + 1;
            mark += 1;
            ti = mark;
        } else {
            return false;
        }
    }
    while pi < pattern.len() && pattern[pi] == b'*' {
        pi += 1;
    }
    pi == pattern.len()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn view(name: &str, internal: &[&str], exported: &[&str]) -> View {
        View {
            name: name.to_string(),
            internal: internal.iter().map(|dep| dep.to_string()).collect(),
            headers: exported.iter().map(|header| header.to_string()).collect(),
            exported: exported.iter().map(|header| header.to_string()).collect(),
            staged: Vec::new(),
        }
    }

    /// A header staged by an install list resolves for a component that
    /// declares the stager, by the path it lands on, whether named alone or
    /// through a wildcard row; for any other it names no owner.
    #[test]
    fn install_list_headers_resolve_for_a_declared_stager() {
        let tree = std::env::temp_dir().join(format!("forge-scan-staged-{}", std::process::id()));
        std::fs::create_dir_all(tree.join("src/sys")).unwrap();
        std::fs::write(tree.join("src/sys/a.h"), "\n").unwrap();
        std::fs::write(tree.join("src/sys/b.h"), "\n").unwrap();
        std::fs::write(
            tree.join("list.txt"),
            "* - usr/include/os/one.h one.h\n* - usr/include/stdint.h stdint.h\n\
             * - usr/include/sys sys/*.h\n",
        )
        .unwrap();
        let m = crate::manifest::parse(
            "name = \"stager\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"data\"\nsources = []\n\
             source_root = \"src\"\ninstall_list = \"list.txt\"\n",
        )
        .expect("manifest parses");
        let staged = staged_headers(&tree, &m);
        assert_eq!(
            staged,
            [
                "usr/include/os/one.h",
                "usr/include/stdint.h",
                "usr/include/sys/a.h",
                "usr/include/sys/b.h"
            ]
        );
        let mut stager = view("stager", &[], &[]);
        stager.staged = staged.clone();
        let views = BTreeMap::from([
            (String::from("stager"), stager),
            (String::from("user"), view("user", &["stager"], &[])),
            (String::from("other"), view("other", &[], &[])),
        ]);
        assert_eq!(origin("sys/b.h", &views["user"], &views), Origin::Allowed);
        assert!(!matches!(
            origin("stdint.h", &views["other"], &views),
            Origin::Undeclared(_) | Origin::Allowed
        ));
        // Without the dependency, a staged header names no owner.
        assert_ne!(origin("os/one.h", &views["other"], &views), Origin::Allowed);
        std::fs::remove_dir_all(&tree).ok();
    }

    #[test]
    fn parses_include_and_import_lines() {
        assert_eq!(
            parse_include_line("#include <linux/types.h>").as_deref(),
            Some("linux/types.h")
        );
        assert_eq!(
            parse_include_line("  #  import \"Foundation/Foundation.h\"").as_deref(),
            Some("Foundation/Foundation.h")
        );
        assert_eq!(
            parse_include_line("#include <a.h> // trailing note").as_deref(),
            Some("a.h")
        );
        assert_eq!(parse_include_line("#include_next <stdio.h>"), None);
        assert_eq!(parse_include_line("#includex <a.h>"), None);
        assert_eq!(parse_include_line("#include"), None);
        assert_eq!(parse_include_line("int x = 1;"), None);
    }

    #[test]
    fn normalizes_dot_segments_and_refuses_escape() {
        assert_eq!(
            normalize("./include/hello.h").as_deref(),
            Some("include/hello.h")
        );
        assert_eq!(
            normalize("src/../include/hello.h").as_deref(),
            Some("include/hello.h")
        );
        assert_eq!(normalize("../hello.h"), None);
    }

    #[test]
    fn matches_headers_by_path_or_basename() {
        assert!(matches_include("include/hello.h", "hello.h"));
        assert!(matches_include("include/sub/a.h", "sub/a.h"));
        assert!(matches_include("a.h", "a.h"));
        assert!(!matches_include("include/other.h", "a.h"));
    }

    #[test]
    fn resolves_self_deps_undeclared_and_host_headers() {
        let mut views = BTreeMap::new();
        views.insert("app".to_string(), view("app", &["lib"], &[]));
        views.insert("lib".to_string(), view("lib", &[], &["include/a.h"]));
        views.insert("other".to_string(), view("other", &[], &["include/b.h"]));
        let app = &views["app"];
        assert_eq!(origin("a.h", app, &views), Origin::Allowed);
        assert_eq!(
            origin("b.h", app, &views),
            Origin::Undeclared("other".to_string())
        );
        assert_eq!(origin("linux/types.h", app, &views), Origin::Host);
        assert_eq!(origin("sys/types.h", app, &views), Origin::Host);
        assert_eq!(origin("/usr/include/z.h", app, &views), Origin::Host);
        assert_eq!(
            origin("definitely-not-in-the-tree.h", app, &views),
            Origin::Unknown
        );
    }

    /// `check` refuses an include of a header that a component exports but
    /// the includer does not declare, and accepts it once declared.
    #[test]
    fn check_refuses_an_undeclared_exporter() {
        let tree =
            std::env::temp_dir().join(format!("forge-scan-undeclared-{}", std::process::id()));
        let write = |rel: &str, text: &str| {
            let path = tree.join(rel);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(path, text).unwrap();
        };
        let app = |deps: &str| {
            format!(
                "name = \"app\"\nlayer = \"apps\"\nkind = \"executable\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nsources = [\"main.c\"]\ndeps.internal = [{deps}]\n"
            )
        };
        write(
            "foundation/liba/manifest.toml",
            "name = \"liba\"\nlayer = \"foundation\"\nkind = \"dylib\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nsources = [\"include/**.h\"]\n[exports]\nheaders = [\"include/**.h\"]\n",
        );
        write("foundation/liba/include/a.h", "#define A 1\n");
        write("apps/app/main.c", "#include <a.h>\n");
        write("apps/app/manifest.toml", &app(""));
        let manifests = crate::manifest::load_all(&tree).unwrap();
        let err = check(&tree, &manifests, &[String::from("app")]).unwrap_err();
        assert!(
            err.contains(
                "E-UNDECLARED-DEP: app: apps/app/main.c includes <a.h> exported by 'liba'"
            ),
            "{err}"
        );
        write("apps/app/manifest.toml", &app("\"liba\""));
        let manifests = crate::manifest::load_all(&tree).unwrap();
        check(&tree, &manifests, &[String::from("app")]).expect("liba is declared");
        std::fs::remove_dir_all(&tree).ok();
    }

    #[test]
    fn self_headers_win_over_host_names() {
        let mut views = BTreeMap::new();
        views.insert(
            "app".to_string(),
            view("app", &[], &["include/sys/types.h"]),
        );
        let app = &views["app"];
        assert_eq!(origin("sys/types.h", app, &views), Origin::Allowed);
    }

    #[test]
    fn glob_matches_manifest_patterns() {
        assert!(glob("src/**.c", "src/hello.c"));
        assert!(glob("src/**.c", "src/sub/hello.c"));
        assert!(glob("include/**.h", "include/hello.h"));
        assert!(!glob("src/**.c", "include/hello.h"));
    }
}
