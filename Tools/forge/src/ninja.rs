// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use crate::flags::{self, Format, Target, SYSROOT};
use crate::manifest::Manifest;
use std::collections::{BTreeMap, BTreeSet};
use std::path::{Path, PathBuf};

/// Bundle kinds and their extension (S01, S03).
const BUNDLES: &[(&str, &str)] = &[
    ("app", ".app"),
    ("xpc-service", ".xpc"),
    ("dext", ".dext"),
    ("plugin", ".plugin"),
    ("bundle", ".bundle"),
    ("kext", ".kext"),
];

/// What `forge build` hands ninja, and the links it checks afterwards.
pub struct Emitted {
    pub text: String,
    /// (component, output relative to `build/<target>/`) for every link edge.
    pub links: Vec<(String, String)>,
    /// Every compile edge, for `forge flags`.
    pub compiles: Vec<Compile>,
}

/// One compile edge: what is compiled and the flags that are its own, after
/// those every compile for the target starts with.
pub struct Compile {
    pub component: String,
    /// The ninja rule: `cc`, `cxx`, `objc`, `objcxx`, `as` or `ascpp`.
    pub rule: &'static str,
    /// The source as the manifest's patterns see it; empty for a file a
    /// generator wrote.
    pub source: String,
    /// The object's path, which tells a variant's compile from the plain one.
    pub object: String,
    /// The flag of the `optimize` level, or empty where the target takes none.
    pub optimize: &'static str,
    /// The manifest's flags for this file, one word each.
    pub cflags: Vec<String>,
}

/// What a component has put into its part of the sysroot.
#[derive(Default)]
struct Staged {
    headers: Vec<String>,
    libs: Vec<String>,
}

/// The ninja file for `order` on `target`. `source_dirs` overrides where a
/// component's sources are read from (a patched copy of a vendored tree);
/// everything else reads `source_root`, or the component directory.
/// `ar` is named in the archive rule: `forge build` resolves the archiver from
/// PATH first and passes the name it found.
pub fn emit(
    tree: &Path,
    manifests: &BTreeMap<String, Manifest>,
    order: &[String],
    target: &Target,
    source_dirs: &BTreeMap<String, PathBuf>,
    ar: &str,
) -> Result<Emitted, String> {
    let gaps = crate::links::load_gaps(tree)?;
    let mut out = String::new();
    let mut links = Vec::new();
    let mut compiled = Vec::new();
    out.push_str(&format!("target = {}\n", target.name));
    let base = target.compile_flags(SYSROOT);
    let base = if base.is_empty() {
        base
    } else {
        format!("{base} ")
    };
    // The component's level, which each compile edge sets (ADR-760).
    let level = if target.takes_optimize() {
        "$optimize "
    } else {
        ""
    };
    out.push_str(&format!("rule lib\n  command = {}\n", flags::archive(ar)));
    for (rule, dialect) in [
        ("cc", ""),
        ("cxx", "-x c++ "),
        ("objc", "-x objective-c "),
        ("objcxx", "-x objective-c++ "),
        ("as", ""),
        // A `.s` file is preprocessed too, as Xcode builds one; clang alone
        // runs the preprocessor only for `.S`.
        ("ascpp", "-x assembler-with-cpp "),
    ] {
        out.push_str(&format!(
            "rule {rule}\n  command = clang {base}{level}{dialect}-MD -MF $out.d $includes $cflags -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n"
        ));
    }
    // `forge stage` leaves a copy whose bytes did not change alone, and restat
    // then spares the dependents: a touched header or a relink that wrote the
    // same dylib rebuilds nothing downstream. `$forge` is set by `forge build`.
    out.push_str("rule stage\n  command = $forge stage $in $out\n  restat = 1\n");
    if target.format == Format::MachO {
        out.push_str(&format!(
            "rule stub\n  command = $forge stub {} $in $out\n  restat = 1\n",
            target.arch
        ));
    }
    out.push_str("rule strip\n  command = $forge strip $marks $in $out\n");
    let arch = if target.format == Format::MachO {
        format!("-arch {} ", target.arch)
    } else {
        String::new()
    };
    out.push_str(&format!(
        "rule mig\n  command = mig {arch}$migflags $includes -header $header -sheader $sheader -user $user -server $server $in\n\
         rule byacc\n  command = byacc -d -o $out $in\n\
         rule plist\n  command = cp $in $out\n\
         rule symlink\n  command = mkdir -p $$(dirname $out) && ln -sfn $link $out\n\
         rule generate\n  command = $argv\n\
         rule recipe\n  command = $forge --root {} recipe -t $target $component\n  \
         pool = console\n  restat = 1\n\
         rule interface\n  command = $forge interface $in $out\n  restat = 1\n\
         rule unifdef\n  command = unifdef -x 2 $flags -o $out $in\n",
        shell_words(&[tree.display().to_string()])?
    ));
    let mut rules = BTreeSet::new();
    let mut upward_stubs: BTreeSet<String> = BTreeSet::new();
    let mut edges = String::new();
    let mut interfaces = BTreeSet::new();
    let mut staged: BTreeMap<&str, Staged> = BTreeMap::new();
    let mut aliases: BTreeSet<String> = BTreeSet::new();
    let mut buildable: BTreeSet<String> = order.iter().cloned().collect();
    for name in order {
        buildable.extend(link_closure(&manifests[name], manifests));
    }
    for (name, m) in manifests {
        if !buildable.contains(name) {
            continue;
        }
        if let Some((alias, link)) = stub_alias(m) {
            if !aliases.insert(alias.clone()) {
                continue;
            }
            let source = alias_source(m).expect("stub_alias has a source");
            // A real library may depend on a stub this alias points at, so
            // the link is created without waiting for that library; whoever
            // links the re-exporting library already orders its build.
            let input = if stub_output(m).is_some() {
                format!(" {}", esc(&source)?)
            } else {
                String::new()
            };
            edges.push_str(&format!(
                "build {}: symlink{}\n  link = {}\n",
                esc(&alias)?,
                input,
                esc(&link)?
            ));
        }
    }
    for name in order {
        let m = &manifests[name];
        if m.kind == crate::recipe::KIND {
            let made = recipe_edges(
                tree,
                manifests,
                m,
                target,
                &staged,
                &mut interfaces,
                &mut edges,
            )?;
            staged.insert(name, made);
            continue;
        }
        let src_dir = source_dirs
            .get(name)
            .cloned()
            .unwrap_or_else(|| m.source_dir());
        let files = list_files(&tree.join(&src_dir));
        let mut headers: Vec<String> = Vec::new();
        for (to, from) in exported_headers(m, &files)? {
            edges.push_str(&format!(
                "build {}: stage {}\n",
                esc(&to)?,
                esc(&from_build(&src_dir.join(from)))?
            ));
            headers.push(to);
        }
        let generated = generate_edges(tree, m, &src_dir, &mut edges)?;
        if let Some(to) = stub_output(m) {
            let from = from_build(&m.dir.join(&m.stub));
            edges.push_str(&format!("build {}: stub {}\n", esc(&to)?, esc(&from)?));
        }
        // An upward producer (S01, ADR-133) is not in `order`, and neither is
        // what it re-exports; their stub dylibs still get an edge, from the
        // producer's own manifest.
        for up in &link_closure(m, manifests) {
            if order.contains(up) || !upward_stubs.insert(up.clone()) {
                continue;
            }
            let u = &manifests[up.as_str()];
            let Some(to) = stub_output(u) else {
                return Err(format!(
                    "error: E-UPWARD: {} links {up} upward, but {up} has no stub = \"<file>.tbd\"",
                    m.name
                ));
            };
            let from = from_build(&u.dir.join(&u.stub));
            edges.push_str(&format!("build {}: stub {}\n", esc(&to)?, esc(&from)?));
        }
        for (to, edge) in install_edges(tree, m, &src_dir, &files, &generated, target)? {
            if headers.contains(&to) {
                return Err(format!(
                    "error: E-SCHEMA: {name}: two installs land on {to}"
                ));
            }
            edges.push_str(&edge);
            headers.push(to);
        }
        let from = Sources {
            dir: &src_dir,
            files: &files,
            generated: &generated,
        };
        let objs = compile_edges(
            manifests,
            m,
            &from,
            &staged,
            target,
            &mut edges,
            &mut compiled,
        )?;
        // A component that links with nothing to link would leave its output
        // unwritten and the build green. A component declared `incomplete`
        // that names no source at all is a carried tree (SYSTEM-DESIGN.md 3.2
        // lists it before anything in it is built), so it makes no claim to
        // link; the error stays for a component that lists sources which
        // produce no object.
        let declared_but_unbuilt = m.state == "incomplete" && m.all_sources().next().is_none();
        let linking = m.kind == "static-lib" || crate::macho::filetype(&m.kind).is_some();
        if objs.is_empty() && linking && !declared_but_unbuilt {
            return Err(format!(
                "error: E-SCHEMA: {name}: kind '{}' links its objects, and its sources compile to none",
                m.kind
            ));
        }
        let artifact = if objs.is_empty() {
            None
        } else {
            artifact(m, target)
        };
        let Some(mut artifact) = artifact else {
            staged.insert(
                name,
                Staged {
                    headers,
                    libs: Vec::new(),
                },
            );
            continue;
        };
        if artifact.rule != "lib" {
            let apple = !m.deps.upward.is_empty() || !m.alias_lists.is_empty();
            if apple && !artifact.rule.ends_with("_ld64") {
                artifact.rule.push_str("_ld64");
            }
            let command = target.link_with(&m.kind, apple).ok_or_else(|| {
                format!(
                    "error: E-FLAGS: {}: the flag table has no link for kind '{}' on {}",
                    m.name, m.kind, target.name
                )
            })?;
            if rules.insert(artifact.rule.clone()) {
                out.push_str(&format!("rule {}\n  command = {command}\n", artifact.rule));
            }
            links.push((m.name.clone(), artifact.path.clone()));
        }
        artifact.flags = link_flags(m, manifests);
        let mut ldflags = m
            .flags
            .get(target.name)
            .map(|f| f.ldflags.clone())
            .unwrap_or_default();
        for symbol in gaps.link_allowance(&m.name, target.name) {
            ldflags.push(String::from("-U"));
            ldflags.push(symbol);
        }
        artifact.ldflags = shell_words(&ldflags)?;
        for dep in &m.deps.upward {
            if let Some(stub) = stub_output(&manifests[dep]) {
                artifact.implicit.push(stub);
            }
        }
        let (_, lib_dirs) = dep_dirs(m, manifests);
        for dir in lib_dirs {
            artifact.flags.push(format!("-L {dir}"));
        }
        artifact
            .flags
            .push(format!("-L {0} -F {0}", sysroot_path("reexports", "")));
        artifact.implicit.extend(alias_inputs(m, manifests));
        let mut libs = Vec::new();
        for dep in &m.deps.internal {
            if let Some(stub) = stub_output(&manifests[dep]) {
                libs.push(stub);
                continue;
            }
            let stub = manifests[dep]
                .exports
                .libs
                .iter()
                .find(|l| l.ends_with(".tbd"));
            if let Some(stub) = stub {
                return Err(format!(
                    "error: E-NOT-BUILT S03: {name} links {dep} through its stub {stub}, \
                     and nothing writes .tbd stubs yet"
                ));
            }
            // Any other kind gives its dependents headers only: the layer
            // table's "exported headers only" edges, such as one on the kernel.
            if let Some(from) = staged.get(dep.as_str()) {
                libs.extend(from.libs.iter().cloned());
            }
        }
        edges.push_str(&artifact.build(&objs, &libs));
        let lib = if stages_lib(m) {
            let to = staged_lib(m);
            edges.push_str(&format!("build {to}: stage {}\n", artifact.path));
            if m.install_name == "/usr/lib/libSystem.B.dylib" {
                edges.push_str(&libsystem_layout(m, &to));
            }
            for link in &m.exports.lib_links {
                let (dir, file) = to.rsplit_once('/').unwrap_or(("", &to));
                edges.push_str(&format!(
                    "build {dir}/{link}: symlink | {to}\n  link = {file}\n"
                ));
            }
            if m.kind == "framework" {
                let base = sysroot_path(
                    &m.name,
                    &format!("{}/{}.framework", framework_dir(m), m.name),
                );
                edges.push_str(&framework_links(m, &base));
            }
            Some(to)
        } else {
            None
        };
        staged.insert(
            name,
            Staged {
                headers,
                libs: lib.into_iter().collect(),
            },
        );
    }
    out.push('\n');
    out.push_str(&edges);
    Ok(Emitted {
        text: out,
        links,
        compiles: compiled,
    })
}

/// The compile edges of one component for `target`, without building
/// anything else (`forge flags`). What a file is compiled with does not depend
/// on what the component links, so it is taken alone, with no dependencies:
/// its header search path is then short, and that is not among the flags asked
/// for.
pub fn compiles(
    tree: &Path,
    manifests: &BTreeMap<String, Manifest>,
    name: &str,
    target: &Target,
    source_dirs: &BTreeMap<String, PathBuf>,
) -> Result<Vec<Compile>, String> {
    let mut alone = BTreeMap::new();
    let mut m = manifests[name].clone();
    m.deps = Default::default();
    m.reexports.clear();
    alone.insert(name.to_string(), m);
    let order = [name.to_string()];
    Ok(emit(tree, &alone, &order, target, source_dirs, "ar")?.compiles)
}

/// The language a source file is built as, by extension (S01).
enum Lang {
    Compile(&'static str),
    Mig,
    Byacc,
    NotBuilt(&'static str, &'static str),
}

fn language(src: &str) -> Option<Lang> {
    Some(match src.rsplit('.').next()? {
        "c" => Lang::Compile("cc"),
        "m" => Lang::Compile("objc"),
        "mm" => Lang::Compile("objcxx"),
        "cc" | "cpp" | "cxx" => Lang::Compile("cxx"),
        "S" => Lang::Compile("as"),
        "s" => Lang::Compile("ascpp"),
        "defs" => Lang::Mig,
        "y" => Lang::Byacc,
        "iig" => Lang::NotBuilt("S10", "iig, the DriverKit interface generator"),
        "swift" => Lang::NotBuilt("S02", "the stage-1 Swift compiler (W2)"),
        _ => return None,
    })
}

/// A compile to write: (object, rule, input, the source's name for
/// `file_flags`, a variant's flags).
type Planned<'a> = (String, &'static str, String, String, Option<&'a [String]>);

/// What a component compiles from: its source directory, the files in it, and
/// what its `generate` steps write.
struct Sources<'a> {
    dir: &'a Path,
    files: &'a [String],
    generated: &'a [String],
}

/// Writes one component's compile edges (and the mig and byacc edges whose
/// output they compile) and returns its objects. Every compile of the
/// component waits for the headers those generators write, since any of its
/// sources may include one.
fn compile_edges(
    manifests: &BTreeMap<String, Manifest>,
    m: &Manifest,
    from: &Sources,
    staged: &BTreeMap<&str, Staged>,
    target: &Target,
    edges: &mut String,
    compiled: &mut Vec<Compile>,
) -> Result<Vec<String>, String> {
    let Sources {
        dir: src_dir,
        files,
        generated,
    } = *from;
    let comp = &m.name;
    let mut srcs: Vec<&String> = Vec::new();
    let per_target = m.flags.get(target.name).map(|f| f.sources.as_slice());
    for pattern in m.sources.iter().chain(per_target.unwrap_or_default()) {
        let mut matched = false;
        for file in files.iter().filter(|f| glob(pattern, f)) {
            matched = true;
            if !srcs.contains(&file) {
                srcs.push(file);
            }
        }
        if !matched && !pattern.contains(['*', '?']) {
            return Err(format!(
                "error: E-SCHEMA: {comp}: source '{pattern}' names no file under {}",
                src_dir.display()
            ));
        }
    }
    // A `mig_server` pattern that names no compiled `.defs` would leave a
    // server side out without a word.
    if let Some(pattern) = m.mig_server.iter().find(|p| {
        !srcs
            .iter()
            .any(|s| s.ends_with(".defs") && glob(p, s.as_str()))
    }) {
        return Err(format!(
            "error: E-SCHEMA: {comp}: mig_server {pattern} matches no .defs source that is compiled"
        ));
    }
    let gen = format!("{comp}/gen");
    let mut compiles: Vec<Planned> = Vec::new();
    // (rule, outputs, implicit header output, input)
    let mut generators: Vec<(&'static str, Vec<String>, String, String)> = Vec::new();
    for src in &srcs {
        let src = src.as_str();
        let Some(lang) = language(src) else {
            // Headers are listed for the include scan and compile through
            // their includers.
            if crate::scan::is_header(src) {
                continue;
            }
            return Err(format!(
                "error: E-SCHEMA: {comp}: source {src} has an extension no rule builds"
            ));
        };
        let input = from_build(&src_dir.join(src));
        let stem = Path::new(src)
            .file_stem()
            .map(|s| s.to_string_lossy().into_owned())
            .unwrap_or_default();
        match lang {
            Lang::Compile(rule) => {
                compiles.push((
                    format!("{comp}/{}.o", src.replace('/', "_")),
                    rule,
                    input,
                    src.to_string(),
                    None,
                ));
            }
            Lang::Mig => {
                // The client side, and the server side too where `mig_server`
                // names the file.
                let mut sides = vec![format!("{gen}/{stem}User.c")];
                if m.mig_server.iter().any(|p| glob(p, src)) {
                    sides.push(format!("{gen}/{stem}Server.c"));
                }
                for c in &sides {
                    compiles.push((format!("{c}.o"), "cc", c.clone(), String::new(), None));
                }
                generators.push(("mig", sides, format!("{gen}/{stem}.h"), input));
            }
            Lang::Byacc => {
                let c = format!("{gen}/{stem}.c");
                compiles.push((format!("{c}.o"), "cc", c.clone(), String::new(), None));
                generators.push(("byacc", vec![c], format!("{gen}/{stem}.h"), input));
            }
            Lang::NotBuilt(stage, what) => {
                return Err(format!(
                    "error: E-NOT-BUILT {stage}: {comp}: {src} needs {what}, which is not built yet"
                ));
            }
        }
    }
    for variant in &m.variant {
        if !variant.targets.is_empty() && !variant.targets.iter().any(|t| t == target.name) {
            continue;
        }
        let mut matched = false;
        let mut seen = BTreeSet::new();
        // Apple's variant archives compile their own include-filtered source
        // list, so a variant may also name a file the normal archives never
        // compile (Libc's sys/getgroups.c is only in the $DARWIN_EXTSN one).
        let mut pool: Vec<String> = srcs.iter().map(|s| s.to_string()).collect();
        for file in files {
            if !pool.contains(file) && language(file).is_some() {
                pool.push(file.clone());
            }
        }
        for src in &pool {
            if !variant.files.iter().any(|p| source_glob(p, src)) || !seen.insert(src.as_str()) {
                continue;
            }
            matched = true;
            let Some(Lang::Compile(rule)) = language(src) else {
                return Err(format!(
                    "error: E-SCHEMA: {comp}: variant '{}' matches {src}, which no compile rule builds",
                    variant.name
                ));
            };
            compiles.push((
                format!(
                    "{comp}/variants/{}/{}.o",
                    variant.name,
                    src.replace('/', "_")
                ),
                rule,
                from_build(&src_dir.join(src)),
                src.to_string(),
                Some(variant.cflags.as_slice()),
            ));
        }
        if !matched {
            return Err(format!(
                "error: E-SCHEMA: {comp}: variant '{}' matches no source for {}",
                variant.name, target.name
            ));
        }
    }
    // A `generate` step's source output is compiled like a mig or byacc one.
    for path in generated {
        if let Some(Lang::Compile(rule)) = language(path) {
            compiles.push((format!("{path}.o"), rule, path.clone(), String::new(), None));
        }
    }
    let cxx_dirs: Vec<String> = m
        .deps
        .internal
        .iter()
        .filter_map(|dep| {
            let cxx = sysroot_path(dep, "usr/include/c++/v1");
            let prefix = format!("{cxx}/");
            let staged_headers = &staged.get(dep.as_str())?.headers;
            staged_headers
                .iter()
                .any(|h| h.starts_with(&prefix))
                .then_some(cxx)
        })
        .collect();
    let mut includes = include_flags(manifests, m, src_dir, target, &cxx_dirs);
    // A dependency that stages a framework's headers is searched as a
    // framework directory, so `<IOKit/IOReturn.h>` finds IOKit.framework.
    let mut framework_deps = Vec::new();
    let dirs = [
        "System/Library/Frameworks",
        "System/Library/PrivateFrameworks",
    ];
    for (dep, dir) in m
        .deps
        .internal
        .iter()
        .flat_map(|dep| dirs.map(|dir| (dep, dir)))
    {
        let frameworks = sysroot_path(dep, dir);
        let headers: Vec<(&String, &str)> = staged
            .get(dep.as_str())
            .map(|s| {
                s.headers
                    .iter()
                    .filter_map(|h| {
                        let rest = h.strip_prefix(&frameworks)?.strip_prefix('/')?;
                        rest.contains(".framework/").then_some((h, rest))
                    })
                    .collect()
            })
            .unwrap_or_default();
        if !headers.is_empty() {
            framework_deps.push((frameworks, headers));
        }
    }
    // clang takes a framework from the first directory that has it and does
    // not look in the next one for a header that one lacks. When dependencies
    // stage parts of the same framework (xnu's IOKit headers, IOKitUser's,
    // IOUSBFamily's), the component gets one directory with all of them, as
    // Apple's SDK holds a framework in one place.
    // A component that compiles nothing searches nothing.
    let mut merged_frameworks: Vec<String> = Vec::new();
    if compiles.is_empty() {
        framework_deps.clear();
    }
    if framework_deps.len() > 1 {
        let root = format!("{comp}/frameworks");
        let mut from: BTreeMap<String, &String> = BTreeMap::new();
        for (_, headers) in &framework_deps {
            for (h, rest) in headers {
                let to = format!("{root}/{rest}");
                if let Some(other) = from.insert(to.clone(), h) {
                    return Err(format!(
                        "error: E-FRAMEWORK-CLASH: {comp}: {other} and {h} both stage {rest}"
                    ));
                }
            }
        }
        for (to, h) in &from {
            edges.push_str(&format!("build {}: stage {}\n", esc(to)?, esc(h)?));
            merged_frameworks.push(to.clone());
        }
        includes.push_str(&format!(" -iframework {root}"));
    } else {
        for (frameworks, _) in &framework_deps {
            includes.push_str(&format!(" -iframework {frameworks}"));
        }
    }
    if !generators.is_empty() || !generated.is_empty() {
        includes.push_str(&format!(" -I{gen}"));
    }
    let includes = value(includes.trim_start())?;
    for (rule, outputs, header, input) in &generators {
        let outs = outputs
            .iter()
            .map(|o| esc(o))
            .collect::<Result<Vec<_>, _>>()?;
        let mut implicit = vec![esc(header)?];
        if *rule == "mig" && outputs.get(1).is_some() {
            implicit.push(esc(&server_header(header))?);
        }
        edges.push_str(&format!(
            "build {} | {}: {rule} {}\n",
            outs.join(" "),
            implicit.join(" "),
            esc(input)?
        ));
        if *rule == "mig" {
            let (server, sheader) = match outputs.get(1) {
                Some(server) => (value(server)?, value(&server_header(header))?),
                None => (String::from("/dev/null"), String::from("/dev/null")),
            };
            edges.push_str(&format!(
                "  header = {}\n  sheader = {sheader}\n  user = {}\n  server = {server}\n  migflags = {}\n  includes = {}\n",
                value(header)?,
                value(&outputs[0])?,
                shell_words(&m.mig_flags)?,
                mig_includes(&includes)
            ));
        }
    }
    // Order-only: the depfile names the headers a source really includes, so
    // a staged header nobody includes rebuilds nothing.
    let mut waits: Vec<&String> = generators.iter().map(|g| &g.2).collect();
    waits.extend(generated);
    waits.extend(&merged_frameworks);
    for dep in &m.deps.internal {
        if let Some(s) = staged.get(dep.as_str()) {
            waits.extend(&s.headers);
        }
    }
    let order_only = if waits.is_empty() {
        String::new()
    } else {
        let waits = waits
            .iter()
            .map(|w| esc(w))
            .collect::<Result<Vec<_>, _>>()?;
        format!(" || {}", waits.join(" "))
    };
    let cflags: &[String] = m
        .flags
        .get(target.name)
        .map(|f| f.cflags.as_slice())
        .unwrap_or_default();
    let mut objs = Vec::new();
    let mut used = vec![false; m.file_flags.len()];
    for (obj, rule, input, name, variant_flags) in compiles {
        edges.push_str(&format!(
            "build {}: {rule} {}{order_only}\n  includes = {includes}\n",
            esc(&obj)?,
            esc(&input)?
        ));
        let mut words: Vec<String> = cflags.to_vec();
        // The component's level, or that of the last entry for this file
        // that names one.
        let mut level = m.optimize.as_str();
        for (group, used) in m.file_flags.iter().zip(&mut used) {
            if !name.is_empty() && group.files.iter().any(|p| glob(p, &name)) {
                *used = true;
                if !group.optimize.is_empty() {
                    level = &group.optimize;
                }
                words.extend(group.cflags.iter().cloned());
            }
        }
        if let Some(extra) = variant_flags {
            words.extend(extra.iter().cloned());
        }
        let optimize = if target.takes_optimize() {
            flags::optimize_flag(level).ok_or_else(|| {
                format!("error: E-SCHEMA: {comp}: optimize = {level:?} is not a level")
            })?
        } else {
            ""
        };
        if !optimize.is_empty() {
            edges.push_str(&format!("  optimize = {optimize}\n"));
        }
        if !words.is_empty() {
            edges.push_str(&format!("  cflags = {}\n", shell_words(&words)?));
        }
        compiled.push(Compile {
            component: comp.clone(),
            rule,
            source: name,
            object: obj.clone(),
            optimize,
            cflags: words,
        });
        objs.push(obj);
    }
    // A pattern that matches nothing would drop its flags without a word.
    if let Some(group) = m.file_flags.iter().zip(&used).find(|(_, u)| !**u) {
        return Err(format!(
            "error: E-SCHEMA: {comp}: file_flags for {} matches no source that is compiled",
            group.0.files.join(" ")
        ));
    }
    Ok(objs)
}

/// Writes a component's `generate` edges and returns every file they write,
/// relative to `build/<target>/`. Each output lies under `<name>/gen/`. A file
/// an argument names as `$tree/<path>` is an input of the step, so an edit to
/// it runs the step again; so is everything below a directory named that way
/// (`tree_inputs`). The same holds for a directory of the component's own
/// sources, named in `inputs` or as `$src/<path>`: without the listing a file
/// added below it changed no date the step looked at, and a reused build
/// directory kept the old set. `-I$tree/<dir>` is a search path, not such an
/// argument: it may name a tree of thousands of files of which the step reads
/// a few.
fn generate_edges(
    root: &Path,
    m: &Manifest,
    src_dir: &Path,
    edges: &mut String,
) -> Result<Vec<String>, String> {
    let gen = format!("{}/gen", m.name);
    let src = from_build(src_dir);
    let tree = match prefix().trim_end_matches('/') {
        "" => ".".to_string(),
        up => up.to_string(),
    };
    let mut written: Vec<String> = Vec::new();
    for g in &m.generate {
        let outs: Vec<String> = g.outputs.iter().map(|o| format!("{gen}/{o}")).collect();
        if let Some(twice) = outs.iter().find(|o| written.contains(o)) {
            return Err(format!(
                "error: E-SCHEMA: {}: two generate steps write {twice}",
                m.name
            ));
        }
        // `gen:<path>` is what another step wrote, so ninja orders the two.
        let ins: Vec<String> = g
            .inputs
            .iter()
            .map(|i| match i.strip_prefix("gen:") {
                Some(made) => format!("{gen}/{made}"),
                None => format!("{src}/{i}"),
            })
            .collect();
        let mut argv: Vec<String> = Vec::new();
        // `tool = "forge"` is forge itself, the binary ninja already runs for
        // `stage`; the manifest check allows no other tool.
        let own = g.tool == "forge";
        let mut implicit: Vec<String> = Vec::new();
        let mut reads_dir = false;
        // The directory itself is named already where it is an input.
        let own_dirs = g
            .inputs
            .iter()
            .filter(|i| !i.starts_with("gen:"))
            .map(|i| (i.as_str(), true))
            .chain(
                g.argv
                    .iter()
                    .filter_map(|w| w.strip_prefix("$src/"))
                    .map(|path| (path, false)),
            );
        for (path, named) in own_dirs {
            let path = path.trim_end_matches('/');
            if !root.join(src_dir).join(path).is_dir() {
                continue;
            }
            reads_dir = true;
            for input in tree_inputs(&root.join(src_dir), path)? {
                if !(named && input == path) {
                    implicit.push(esc(&format!("{src}/{input}"))?);
                }
            }
        }
        for word in &g.argv {
            if let Some(path) = word.strip_prefix("$tree/") {
                let path = path.trim_end_matches('/');
                if root.join(path).is_dir() {
                    reads_dir = true;
                    for input in tree_inputs(root, path)? {
                        implicit.push(esc(&format!("{tree}/{input}"))?);
                    }
                } else {
                    implicit.push(esc(&format!("{tree}/{path}"))?);
                }
            }
            match word.as_str() {
                "$in" => argv.extend(ins.iter().cloned()),
                "$out" => argv.extend(outs.iter().cloned()),
                other => argv.push(
                    other
                        .replace("$src", &src)
                        .replace("$gen", &gen)
                        .replace("$tree", &tree),
                ),
            }
        }
        let esc_all = |paths: &[String]| -> Result<String, String> {
            Ok(paths
                .iter()
                .map(|p| esc(p))
                .collect::<Result<Vec<_>, _>>()?
                .join(" "))
        };
        if own {
            implicit.push("$forge".to_string());
        }
        let implicit = match implicit.is_empty() {
            true => String::new(),
            false => format!(" | {}", implicit.join(" ")),
        };
        edges.push_str(&format!(
            "build {}: generate {}{implicit}\n  argv = {}{}\n",
            esc_all(&outs)?,
            esc_all(&ins)?,
            if own { "$forge " } else { "" },
            shell_words(&argv)?
        ));
        // `forge stage` leaves an unchanged copy alone. Without restat ninja
        // would find it older than a source that was only touched, every time.
        if reads_dir {
            edges.push_str("  restat = 1\n");
        }
        written.extend(outs);
    }
    Ok(written)
}

/// The run of an `upstream` component's recipe, which waits for all that its dependencies
/// stage for a compile or a link, and the copy of each file it installs into the sysroot
/// (ADR-565).
fn recipe_edges(
    root: &Path,
    manifests: &BTreeMap<String, Manifest>,
    m: &Manifest,
    target: &Target,
    staged: &BTreeMap<&str, Staged>,
    interfaces: &mut BTreeSet<String>,
    edges: &mut String,
) -> Result<Staged, String> {
    let mut inputs = vec![from_build(Path::new(&m.recipe))];
    for path in &m.recipe_inputs {
        if root.join(path).is_dir() {
            for input in tree_inputs(root, path)? {
                inputs.push(from_build(Path::new(&input)));
            }
        } else {
            inputs.push(from_build(Path::new(path)));
        }
    }
    for name in crate::recipe::closure(m, manifests) {
        if let Some(from) = staged.get(name) {
            inputs.extend(from.headers.iter().cloned());
            for lib in from.libs.iter().filter(|lib| !lib.ends_with(".a")) {
                let stub = crate::recipe::interface(lib);
                if interfaces.insert(stub.clone()) {
                    edges.push_str(&format!(
                        "build {}: interface {} | $forge\n",
                        esc(&stub)?,
                        esc(lib)?
                    ));
                }
                inputs.push(stub);
            }
        }
    }
    if !m.recipe_vendors.is_empty() {
        inputs.push(from_build(Path::new("VENDORS")));
    }
    inputs.sort();
    inputs.dedup();
    let files = crate::recipe::files(m, target);
    let words = |paths: Vec<String>| -> Result<String, String> {
        let words: Result<Vec<String>, String> = paths.iter().map(|path| esc(path)).collect();
        Ok(words?.join(" "))
    };
    let made = files.iter().map(|f| crate::recipe::output(m, f)).collect();
    edges.push_str(&format!(
        "build {}: recipe {} | $forge\n  component = {}\n",
        words(made)?,
        words(inputs)?,
        m.name
    ));
    let mut libs = Vec::new();
    let mut headers = Vec::new();
    for (at, file) in files.iter().enumerate() {
        let to = sysroot_path(&m.name, file);
        edges.push_str(&format!(
            "build {}: stage {}\n",
            esc(&to)?,
            esc(&crate::recipe::output(m, file))?
        ));
        if at < m.libraries.len() {
            libs.push(to);
        } else {
            headers.push(to);
        }
    }
    Ok(Staged { headers, libs })
}

/// The directory `dir` of the tree, every directory below it and every regular
/// file in them, sorted and relative to `root`. An edit changes a file's mtime,
/// and a file added or removed changes that of the directory it is in, which
/// need not be `dir` itself.
fn tree_inputs(root: &Path, dir: &str) -> Result<Vec<String>, String> {
    let mut inputs = Vec::new();
    let mut pending = vec![dir.to_string()];
    while let Some(dir) = pending.pop() {
        let failed = |e: std::io::Error| format!("error: read {}: {e}", root.join(&dir).display());
        for entry in std::fs::read_dir(root.join(&dir)).map_err(failed)? {
            let entry = entry.map_err(failed)?;
            let below = format!("{dir}/{}", entry.file_name().to_string_lossy());
            let path = entry.path();
            if path.is_dir() {
                pending.push(below);
            } else if path.is_file() {
                inputs.push(below);
            }
        }
        inputs.push(dir);
    }
    inputs.sort();
    Ok(inputs)
}

/// The edges of a component's install list for `target`: (sysroot path, the
/// ninja text that puts the file there). A copy is one `stage` edge; a file
/// with a unifdef set goes through `<name>/unifdef/` first, so the staged
/// copy keeps its bytes, and its dependents their objects, when a rerun of
/// unifdef writes the same file.
fn install_edges(
    tree: &Path,
    m: &Manifest,
    src_dir: &Path,
    files: &[String],
    generated: &[String],
    target: &Target,
) -> Result<Vec<(String, String)>, String> {
    if m.install_list.is_empty() {
        return Ok(Vec::new());
    }
    let name = &m.name;
    let text = std::fs::read_to_string(tree.join(&m.install_list)).map_err(|e| {
        format!(
            "error: E-SCHEMA: {name}: cannot read install_list {}: {e}",
            m.install_list
        )
    })?;
    let mut out = Vec::new();
    for row in crate::install::parse(&text, &m.install_list)? {
        if !row.arch.is_empty() && row.arch != target.arch {
            continue;
        }
        // (where it lands under the sysroot part, the file it comes from)
        let mut pairs: Vec<(String, String)> = Vec::new();
        if row.generated {
            let from = format!("{name}/gen/{}", row.from);
            if !generated.contains(&from) {
                return Err(format!(
                    "error: E-SCHEMA: {name}: {} installs gen:{}, which no generate step writes",
                    m.install_list, row.from
                ));
            }
            pairs.push((row.to.clone(), from));
        } else if row.from.contains(['*', '?']) {
            for file in files.iter().filter(|f| glob(&row.from, f)) {
                pairs.push((
                    crate::install::landing(&row.to, &row.from, file),
                    from_build(&src_dir.join(file)),
                ));
            }
        } else if files.contains(&row.from) {
            pairs.push((row.to.clone(), from_build(&src_dir.join(&row.from))));
        }
        if pairs.is_empty() {
            return Err(format!(
                "error: E-SCHEMA: {name}: {} installs {}, which names no file under {}",
                m.install_list,
                row.from,
                src_dir.display()
            ));
        }
        for (to, mut from) in pairs {
            let staged = sysroot_path(name, &to);
            let mut edge = String::new();
            if let Some((begin, end)) = &row.strip {
                let mid = format!("{name}/strip/{to}");
                edge.push_str(&format!(
                    "build {}: strip {} | $forge\n  marks = {}\n",
                    esc(&mid)?,
                    esc(&from)?,
                    shell_words(&[begin.clone(), end.clone()])?
                ));
                from = mid;
            }
            if let Some(flags) = &row.unifdef {
                let mid = format!("{name}/unifdef/{to}");
                edge.push_str(&format!(
                    "build {}: unifdef {}\n  flags = {}\n",
                    esc(&mid)?,
                    esc(&from)?,
                    shell_words(flags)?
                ));
                from = mid;
            }
            edge.push_str(&format!("build {}: stage {}\n", esc(&staged)?, esc(&from)?));
            out.push((staged, edge));
        }
    }
    Ok(out)
}

/// One component's link: which rule runs, where the output lands and what else
/// has to exist beside it (framework symlinks, `Info.plist`).
struct Artifact {
    rule: String,
    path: String,
    install_name: Option<String>,
    /// Linker options this component adds: versions, re-exports, umbrella.
    flags: Vec<String>,
    /// The manifest's `[flags.<target>] ldflags`, shell-quoted.
    ldflags: String,
    extras: String,
    /// Inputs the link waits for without passing them to the linker.
    implicit: Vec<String>,
}

impl Artifact {
    fn plain(rule: String, path: String) -> Self {
        Artifact {
            rule,
            path,
            install_name: None,
            flags: Vec::new(),
            ldflags: String::new(),
            extras: String::new(),
            implicit: Vec::new(),
        }
    }

    fn build(&self, objs: &[String], libs: &[String]) -> String {
        let mut line = if self.rule == "lib" {
            format!("build {}: lib {}\n", self.path, objs.join(" "))
        } else {
            let implicit = if self.implicit.is_empty() {
                String::new()
            } else {
                format!(" | {}", self.implicit.join(" "))
            };
            format!(
                "build {}: {} {} {}{implicit}\n",
                self.path,
                self.rule,
                objs.join(" "),
                libs.join(" ")
            )
        };
        if let Some(install_name) = &self.install_name {
            line.push_str(&format!("  install_name = {install_name}\n"));
        }
        if !self.flags.is_empty() {
            line.push_str(&format!("  link_flags = {}\n", self.flags.join(" ")));
        }
        if !self.ldflags.is_empty() {
            line.push_str(&format!("  ldflags = {}\n", self.ldflags));
        }
        line.push_str(&self.extras);
        line
    }
}

/// The S03 linker contract: Apple's version numbers, re-exported dependents,
/// and the umbrella a libSystem piece names.
fn link_flags(m: &Manifest, manifests: &BTreeMap<String, Manifest>) -> Vec<String> {
    let mut flags = Vec::new();
    if !m.current_version.is_empty() {
        flags.push(format!("-current_version {}", m.current_version));
    }
    if !m.compatibility_version.is_empty() {
        flags.push(format!(
            "-compatibility_version {}",
            m.compatibility_version
        ));
    }
    if !m.umbrella.is_empty() {
        flags.push(format!("-umbrella {}", m.umbrella));
    }
    for (flag, lists) in [
        ("-exported_symbols_list", &m.exported_symbols),
        ("-unexported_symbols_list", &m.unexported_symbols),
        ("-order_file", &m.order_files),
        ("-alias_list", &m.alias_lists),
    ] {
        for list in lists {
            flags.push(format!("{flag} {}", from_build(Path::new(list))));
        }
    }
    for dep in &m.reexports {
        flags.push(link_as(&manifests[dep], "reexport"));
    }
    for dep in &m.deps.upward {
        flags.push(link_as(&manifests[dep], "upward"));
    }
    flags
}

/// ld64's `-<how>_library <path>` takes a file; a stub linked by name needs
/// the one-word `-<how>-l<name>`.
fn link_as(m: &Manifest, how: &str) -> String {
    let input = link_input(m);
    match input.strip_prefix("-l") {
        Some(name) => format!("-{how}-l{name}"),
        None => format!("-{how}_library {input}"),
    }
}

/// Where a component's artifact lands under `build/<target>/`, relative to the
/// build root; `None` for a kind that produces no artifact. `forge sdk` and
/// `forge shell` ask here instead of re-deriving names, so a component whose
/// `exports.libs` renames its output cannot land under a guessed name.
pub(crate) fn output_path(m: &Manifest, target: &Target) -> Option<String> {
    artifact(m, target).map(|a| a.path)
}

fn artifact(m: &Manifest, target: &Target) -> Option<Artifact> {
    let kind = m.kind.as_str();
    let rule = format!("link_{kind}");
    let exported = || m.exports.libs.first().cloned();
    match kind {
        "static-lib" | "data" => {
            exported().map(|lib| Artifact::plain(String::from("lib"), format!("{}/{lib}", m.name)))
        }
        "dylib" => {
            let lib = dylib_name(m);
            let mut a = Artifact::plain(rule, format!("{}/{lib}", m.name));
            a.install_name = Some(install_name(m, &lib));
            let lists = [
                &m.exported_symbols,
                &m.unexported_symbols,
                &m.order_files,
                &m.alias_lists,
            ];
            for list in lists.into_iter().flatten() {
                a.implicit.push(from_build(Path::new(list)));
            }
            Some(a)
        }
        "dynamic-linker" => {
            let lib = exported().unwrap_or_else(|| String::from("dyld"));
            let mut a = Artifact::plain(rule, format!("{}/{lib}", m.name));
            a.install_name = Some(install_name(m, &lib));
            Some(a)
        }
        "framework" if target.format == Format::MachO => Some(framework(m, rule)),
        _ if target.format == Format::MachO => BUNDLES
            .iter()
            .find(|(k, _)| *k == kind)
            .map(|(_, ext)| bundle(m, ext, rule)),
        _ => None,
    }
    .or_else(|| {
        // Everything else, and a bundle kind on a target without bundles,
        // links to a plain file beside the component's build directory; the
        // flag table says whether that kind links on this target at all.
        (!matches!(kind, "static-lib" | "data"))
            .then(|| Artifact::plain(format!("link_{kind}"), format!("{}/{}", m.name, m.name)))
    })
}

fn framework_version(m: &Manifest) -> &str {
    if m.framework_version.is_empty() {
        "A"
    } else {
        &m.framework_version
    }
}

/// The directory of the sysroot a framework is staged in: the one its install
/// name puts it in, `System/Library/Frameworks` when that is an `@rpath`.
fn framework_dir(m: &Manifest) -> &str {
    m.install_name
        .split_once(&format!("/{}.framework/", m.name))
        .and_then(|(dir, _)| dir.strip_prefix('/'))
        .unwrap_or("System/Library/Frameworks")
}

/// The two links that make a framework's current version the one a program
/// links, for the bundle at `base`.
fn framework_links(m: &Manifest, base: &str) -> String {
    let (name, version) = (&m.name, framework_version(m));
    format!(
        "build {base}/Versions/Current: symlink {base}/Versions/{version}/{name}\n  link = {version}\n\
         build {base}/{name}: symlink {base}/Versions/Current\n  link = Versions/Current/{name}\n"
    )
}

fn framework(m: &Manifest, rule: String) -> Artifact {
    let version = framework_version(m);
    let base = format!("{}/{}.framework", m.name, m.name);
    let path = format!("{base}/Versions/{version}/{}", m.name);
    let mut a = Artifact::plain(rule, path);
    a.install_name = Some(install_name(
        m,
        &format!("{}.framework/Versions/{version}/{}", m.name, m.name),
    ));
    a.extras = framework_links(m, &base);
    a
}

/// An app, xpc-service, dext, plugin, bundle or kext: the binary goes to
/// `Contents/MacOS/` and the plist template is copied beside it.
fn bundle(m: &Manifest, ext: &str, rule: String) -> Artifact {
    let base = format!("{}/{}{ext}", m.name, m.name);
    let mut a = Artifact::plain(rule, format!("{base}/Contents/MacOS/{}", m.name));
    if !m.info_plist.is_empty() {
        let plist = format!("{base}/Contents/Info.plist");
        a.extras = format!(
            "build {plist}: plist {}{}/{}\n",
            prefix(),
            m.dir.display(),
            m.info_plist
        );
        a.implicit.push(plist);
    }
    a
}

/// The `-install_name` a dylib or framework carries (S03): the manifest's value
/// when it has one, otherwise an `@rpath` path the dyld search finds.
fn install_name(m: &Manifest, fallback: &str) -> String {
    if m.install_name.is_empty() {
        format!("@rpath/{fallback}")
    } else {
        m.install_name.clone()
    }
}

/// A dependent links a producer's exported `.tbd` stub by name (import-only
/// linking, S03); without a stub it links the artifact the build produced,
/// as staged into the producer's part of the sysroot.
fn link_input(m: &Manifest) -> String {
    if let Some(stub) = stub_output(m) {
        return stub;
    }
    match m.exports.libs.iter().find(|l| l.ends_with(".tbd")) {
        Some(stub) => format!(
            "-l{}",
            stub.trim_end_matches(".tbd").trim_start_matches("lib")
        ),
        None => staged_lib(m),
    }
}

/// Where a component's hand-written `.tbd` stub is staged as the Mach-O stub
/// dylib a linker reads: `sysroot/<name>/usr/lib/<stem>.stub.dylib` (ADR-133).
pub(crate) fn stub_output(m: &Manifest) -> Option<String> {
    if m.stub.is_empty() {
        return None;
    }
    let file = m.stub.rsplit('/').next().unwrap_or(&m.stub);
    let stem = file.trim_end_matches(".tbd");
    Some(sysroot_path(&m.name, &format!("usr/lib/{stem}.stub.dylib")))
}

/// ld64 finds a re-exported library by the basename of its install name in
/// the `-L` directories. A component's stub is staged under its own
/// `.stub.dylib` name, so expose a link in `sysroot/reexports/<basename>`
/// pointing at it; that lets a dependent of a re-exporting library resolve
/// the re-exports without a second copy of the stub. lld looks for a framework in
/// the `-F` directories instead, by all of its install name from `<name>.framework/` on.
fn alias_source(m: &Manifest) -> Option<String> {
    stub_output(m).or_else(|| {
        if stages_lib(m) && matches!(m.kind.as_str(), "dylib" | "framework") {
            Some(staged_lib(m))
        } else {
            None
        }
    })
}

fn stub_alias(m: &Manifest) -> Option<(String, String)> {
    if m.install_name.is_empty() {
        return None;
    }
    let source = alias_source(m)?;
    let within = if m.kind == "framework" {
        let at = m.install_name.rfind(&format!("/{}.framework/", m.name))?;
        &m.install_name[at + 1..]
    } else {
        m.install_name
            .rsplit('/')
            .next()
            .filter(|b| !b.is_empty())?
    };
    let alias = sysroot_path("reexports", within);
    let up = "../".repeat(1 + within.matches('/').count());
    let link = format!("{up}{}", source.trim_start_matches("sysroot/"));
    Some((alias, link))
}

/// The components one link reads: what it names itself, and what those
/// re-export, transitively. A library's other dependencies are its own
/// affair: the linker never opens them, and a partial build has no edge that
/// makes them.
fn link_closure(m: &Manifest, manifests: &BTreeMap<String, Manifest>) -> BTreeSet<String> {
    let mut closure = BTreeSet::new();
    let mut queue: Vec<&String> = m.deps.internal.iter().chain(&m.deps.upward).collect();
    while let Some(dep) = queue.pop() {
        if closure.insert(dep.clone()) {
            queue.extend(&manifests[dep].reexports);
        }
    }
    closure
}

/// The re-export aliases a component's link may have to resolve.
fn alias_inputs(m: &Manifest, manifests: &BTreeMap<String, Manifest>) -> BTreeSet<String> {
    link_closure(m, manifests)
        .iter()
        .filter_map(|dep| stub_alias(&manifests[dep]))
        .map(|(alias, _)| alias)
        .collect()
}

fn is_stub(m: &Manifest) -> bool {
    m.exports.libs.iter().any(|l| l.ends_with(".tbd"))
}

/// The compatibility layout Apple's `create_dylib_symlinks.sh` and
/// `create_system_framework.sh` install beside libSystem.B.dylib (ADR-158):
/// the unversioned `libSystem.dylib`, the BSD library names that resolve
/// through it, and the System.framework version links. Each is a symlink in
/// the component's part of the sysroot that waits for the staged dylib.
fn libsystem_layout(m: &Manifest, lib: &str) -> String {
    let file = lib.rsplit('/').next().unwrap_or(lib);
    let mut out = String::new();
    for (name, target) in [
        ("libSystem.dylib", file),
        ("libc.dylib", "libSystem.dylib"),
        ("libinfo.dylib", "libSystem.dylib"),
        ("libm.dylib", "libSystem.dylib"),
        ("libpthread.dylib", "libSystem.dylib"),
        ("libdbm.dylib", "libSystem.dylib"),
        ("libpoll.dylib", "libSystem.dylib"),
        ("libdl.dylib", "libSystem.dylib"),
        ("librpcsvc.dylib", "libSystem.dylib"),
        ("libproc.dylib", "libSystem.dylib"),
        ("libgcc_s.1.dylib", "libSystem.dylib"),
    ] {
        let path = sysroot_path(&m.name, &format!("usr/lib/{name}"));
        out.push_str(&format!(
            "build {path}: symlink | {lib}\n  link = {target}\n"
        ));
    }
    let fw = sysroot_path(&m.name, "System/Library/Frameworks/System.framework");
    for (path, target) in [
        (format!("{fw}/Versions/Current"), String::from("B")),
        (
            format!("{fw}/PrivateHeaders"),
            String::from("Versions/Current/PrivateHeaders"),
        ),
        (
            format!("{fw}/Resources"),
            String::from("Versions/Current/Resources"),
        ),
        (
            format!("{fw}/System"),
            String::from("Versions/Current/System"),
        ),
        (
            format!("{fw}/Versions/B/System"),
            format!("../../../../../../usr/lib/{file}"),
        ),
    ] {
        out.push_str(&format!(
            "build {path}: symlink | {lib}\n  link = {target}\n"
        ));
    }
    out
}

/// Where a producer's library is staged: `sysroot/<name><install_path>/<file>`,
/// under `usr/lib` unless the manifest names an `install_path` (Apple's
/// `/usr/lib/system/` for libSystem pieces).
pub(crate) fn staged_lib(m: &Manifest) -> String {
    if m.kind == "framework" {
        let (name, version) = (&m.name, framework_version(m));
        let binary = format!("{name}.framework/Versions/{version}/{name}");
        return sysroot_path(name, &format!("{}/{binary}", framework_dir(m)));
    }
    let output = lib_output(m);
    let file = output.rsplit('/').next().unwrap_or(&output);
    let dir = if m.install_path.is_empty() {
        "usr/lib"
    } else {
        m.install_path.trim_start_matches('/').trim_end_matches('/')
    };
    sysroot_path(&m.name, &format!("{dir}/{file}"))
}

/// `rel` in `component`'s part of the sysroot, relative to `build/<target>/`.
/// Each component stages under its own name, so a dependent's `-I` and `-L`
/// reach the components it declares and no others.
fn sysroot_path(component: &str, rel: &str) -> String {
    format!("{SYSROOT}/{component}/{rel}")
}

fn lib_output(m: &Manifest) -> String {
    match m.exports.libs.first() {
        Some(lib) => format!("{}/{lib}", m.name),
        None if m.kind == "dylib" => format!("{}/{}", m.name, dylib_name(m)),
        None => format!("{}/{}.a", m.name, m.name),
    }
}

/// The file a dylib links to: its first `exports.libs` entry, or Apple's
/// `lib<name>.dylib` for a component whose name does not already start with
/// `lib` (libdispatch stays libdispatch.dylib).
pub(crate) fn dylib_name(m: &Manifest) -> String {
    match m.exports.libs.first() {
        Some(lib) => lib.clone(),
        None if m.name.starts_with("lib") => format!("{}.dylib", m.name),
        None => format!("lib{}.dylib", m.name),
    }
}

/// `-I` for the component's own exported headers, read where its sources
/// live, and for the sysroot part of each declared dep (S01). A dep that is
/// not declared has no path here.
fn include_flags(
    manifests: &BTreeMap<String, Manifest>,
    m: &Manifest,
    src_dir: &Path,
    target: &Target,
    cxx_dirs: &[String],
) -> String {
    let mut flags: Vec<String> = Vec::new();
    for pattern in &m.exports.headers {
        let dir = if pattern.starts_with("include/") {
            src_dir.join("include")
        } else {
            src_dir.to_path_buf()
        };
        let flag = format!("-I{}", from_build(&dir));
        if !flags.contains(&flag) {
            flags.push(flag);
        }
    }
    for dir in &m.include_dirs {
        let flag = format!("-I{}", from_build(&src_dir.join(dir)));
        if !flags.contains(&flag) {
            flags.push(flag);
        }
    }
    if m.private_headers {
        // Apple's order for a system project: System.framework's private
        // headers, then usr/local/include, then usr/include. Only an install
        // list stages the first two.
        let staging: Vec<&String> = m
            .deps
            .internal
            .iter()
            .filter(|dep| !manifests[*dep].install_list.is_empty())
            .collect();
        for rel in [PRIVATE_HEADERS, "usr/local/include"] {
            flags.extend(
                staging
                    .iter()
                    .map(|dep| format!("-isystem {}", sysroot_path(dep, rel))),
            );
        }
    }
    // A dependency staging libc++'s headers gives the component c++/v1 and
    // then clang's own include directory ahead of the C library's headers,
    // the order Apple's clang searches. C++ mode makes XNU's _types headers
    // include <stddef.h> expecting clang's copy, and libc++'s wrappers reach
    // it through `#include_next`; clang searches its builtin directory after
    // forge's -isystem directories unless it is named here, ahead of them.
    if target.format == Format::MachO && !cxx_dirs.is_empty() {
        flags.extend(cxx_dirs.iter().map(|dir| format!("-isystem {dir}")));
        if let Some(clang) = CLANG_INCLUDE.get() {
            flags.push(format!("-isystem {}", shell_word(clang)));
        }
        flags.push(String::from("-nostdinc++"));
    }
    // A dependency's staged headers are the SDK's, so they are system
    // headers, as Xcode passes an SDK's: searched after the component's own,
    // and their warnings are not the component's.
    let (include_dirs, _) = dep_dirs(m, manifests);
    flags.extend(include_dirs.iter().map(|d| format!("-isystem {d}")));
    flags.join(" ")
}

/// The compile's search path as mig takes it: mig knows `-I` alone, so a
/// system directory is an `-I` one, in the same order, and a framework
/// directory is left out (no `.defs` file imports from a framework).
fn mig_includes(includes: &str) -> String {
    let mut out: Vec<String> = Vec::new();
    let mut words = includes.split(' ').filter(|w| !w.is_empty());
    while let Some(word) = words.next() {
        match word {
            "-isystem" => out.extend(words.next().map(|dir| format!("-I{dir}"))),
            "-iframework" => {
                words.next();
            }
            other => out.push(other.to_string()),
        }
    }
    out.join(" ")
}

/// The server-side header mig writes beside `-header`: `x.h` becomes `xServer.h`.
fn server_header(header: &str) -> String {
    match header.strip_suffix(".h") {
        Some(stem) => format!("{stem}Server.h"),
        None => format!("{header}Server.h"),
    }
}

/// Where a component stages the headers the system keeps to itself.
const PRIVATE_HEADERS: &str = "System/Library/Frameworks/System.framework/PrivateHeaders";

/// The sysroot directories, relative to `build/<target>/`, in which `m`
/// finds its declared deps (S01): `usr/include` of each dep that exports
/// headers, and `usr/lib` of each that stages a library. `forge build` and
/// `forge shell` both search exactly these.
pub(crate) fn dep_dirs(
    m: &Manifest,
    manifests: &BTreeMap<String, Manifest>,
) -> (Vec<String>, Vec<String>) {
    let mut include = Vec::new();
    let mut lib = Vec::new();
    for dep in &m.deps.internal {
        let dep_m = &manifests[dep];
        if !dep_m.exports.headers.is_empty() || !dep_m.install_list.is_empty() {
            include.push(sysroot_path(dep, "usr/include"));
        }
        if stages_lib(dep_m) && dep_m.kind != "framework" {
            lib.push(sysroot_path(dep, "usr/lib"));
        }
    }
    // A re-exporting library names its members by install name, and ld64
    // resolves those with -L alone: give the linker the library directories
    // of the whole dependency closure, not only the direct ones.
    let mut seen: BTreeSet<String> = m.deps.internal.iter().cloned().collect();
    let mut queue: Vec<String> = m.deps.internal.clone();
    while let Some(dep) = queue.pop() {
        let dep_m = &manifests[&dep];
        for next in &dep_m.deps.internal {
            if !seen.insert(next.clone()) {
                continue;
            }
            if stages_lib(&manifests[next]) && manifests[next].kind != "framework" {
                lib.push(sysroot_path(next, "usr/lib"));
            }
            queue.push(next.clone());
        }
    }
    (include, lib)
}

/// No edge writes a .tbd yet, so a stub producer has no library to stage.
fn stages_lib(m: &Manifest) -> bool {
    !is_stub(m)
        && matches!(
            m.kind.as_str(),
            "static-lib" | "data" | "dylib" | "framework" | "dynamic-linker"
        )
}

/// (sysroot path, path under the source directory) of each header a
/// component exports. A header keeps its path under the component's sources,
/// less a leading `include/` (S01): `dispatch/**.h` stages
/// `usr/include/dispatch/`, as a dependent's `<dispatch/dispatch.h>` names
/// it, and `include/hello.h` stages `usr/include/hello.h`.
fn exported_headers(m: &Manifest, files: &[String]) -> Result<BTreeMap<String, String>, String> {
    let mut staged: BTreeMap<String, String> = BTreeMap::new();
    for file in files {
        if !m.exports.headers.iter().any(|p| glob(p, file)) {
            continue;
        }
        let rel = file.strip_prefix("include/").unwrap_or(file);
        let to = sysroot_path(&m.name, &format!("usr/include/{rel}"));
        if let Some(other) = staged.get(&to) {
            return Err(format!(
                "error: E-SCHEMA: {}: exported headers {other} and {file} both land on {to}",
                m.name
            ));
        }
        staged.insert(to, file.clone());
    }
    Ok(staged)
}

fn list_files(dir: &Path) -> Vec<String> {
    let mut files = Vec::new();
    walk_files(dir, dir, &mut files);
    files.sort();
    files
}

fn walk_files(root: &Path, dir: &Path, files: &mut Vec<String>) {
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        if path.is_dir() {
            walk_files(root, &path, files);
        } else if let Ok(rel) = path.strip_prefix(root) {
            files.push(rel.display().to_string());
        }
    }
}

fn source_glob(pattern: &str, path: &str) -> bool {
    glob(pattern, path)
        || (!pattern.contains('/')
            && Path::new(path)
                .file_name()
                .is_some_and(|name| glob(pattern, &name.to_string_lossy())))
}

fn glob(pattern: &str, path: &str) -> bool {
    let p: Vec<&str> = pattern.split('/').filter(|s| !s.is_empty()).collect();
    let f: Vec<&str> = path.split('/').filter(|s| !s.is_empty()).collect();
    segs_match(&p, &f)
}

fn segs_match(pat: &[&str], path: &[&str]) -> bool {
    match pat.split_first() {
        None => path.is_empty(),
        Some((seg, rest)) if *seg == "**" => (0..=path.len()).any(|n| segs_match(rest, &path[n..])),
        Some((seg, rest)) if seg.starts_with("**") => {
            let tail = format!("*{}", &seg[2..]);
            (1..=path.len()).any(|n| wildcard(&tail, path[n - 1]) && segs_match(rest, &path[n..]))
        }
        Some((seg, rest)) => {
            !path.is_empty() && wildcard(seg, path[0]) && segs_match(rest, &path[1..])
        }
    }
}

fn wildcard(pat: &str, s: &str) -> bool {
    let (p, s) = (pat.as_bytes(), s.as_bytes());
    let (mut pi, mut si) = (0usize, 0usize);
    let (mut star, mut mark) = (None, 0usize);
    while si < s.len() {
        if pi < p.len() && (p[pi] == b'?' || p[pi] == s[si]) {
            pi += 1;
            si += 1;
        } else if pi < p.len() && p[pi] == b'*' {
            star = Some(pi);
            pi += 1;
            mark = si;
        } else if let Some(st) = star {
            pi = st + 1;
            mark += 1;
            si = mark;
        } else {
            return false;
        }
    }
    while pi < p.len() && p[pi] == b'*' {
        pi += 1;
    }
    pi == p.len()
}

/// A tree path as ninja, running in the build directory, reaches it.
fn from_build(path: &Path) -> String {
    if path.is_absolute() {
        path.display().to_string()
    } else {
        format!("{}{}", prefix(), path.display())
    }
}

/// How far above the tree ninja's working directory sits. `build/<target>/` is
/// the default and two levels up; `BUILD_DIR=.scratch/<what>/<run>` is
/// deeper, so the answer is measured rather than assumed.
static PREFIX: std::sync::OnceLock<String> = std::sync::OnceLock::new();

pub(crate) fn set_build_dir(build_dir: &Path, tree: &Path) {
    // No number of `..` is right for a build directory outside the tree: a link on the
    // way would change what they mean. The tree's own path is.
    let up = match build_dir.strip_prefix(tree) {
        Ok(below) => "../".repeat(below.components().count().max(1)),
        Err(_) => format!("{}/", tree.display()),
    };
    let _ = PREFIX.set(up);
}

fn prefix() -> &'static str {
    PREFIX.get().map(String::as_str).unwrap_or("../../")
}

/// The clang on PATH's own include directory (its builtin stddef.h,
/// stdarg.h, intrinsics). `forge build` sets it; a unit test leaves it unset and
/// the flag is left out.
static CLANG_INCLUDE: std::sync::OnceLock<String> = std::sync::OnceLock::new();

pub(crate) fn set_clang_include(dir: String) {
    let _ = CLANG_INCLUDE.set(dir);
}

/// A path as one shell word: unchanged when it holds only plainly safe
/// characters, single-quoted otherwise.
fn shell_word(path: &str) -> String {
    let safe = !path.is_empty()
        && path
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-_./=:,+@%".contains(&b));
    if safe {
        path.to_string()
    } else {
        format!("'{}'", path.replace('\'', r"'\''"))
    }
}

/// A path in a `build` line: ninja splits on spaces and colons there.
fn esc(path: &str) -> Result<String, String> {
    Ok(one_line(path)?
        .replace('$', "$$")
        .replace(' ', "$ ")
        .replace(':', "$:"))
}

/// A variable value: only `$` is special to ninja there.
pub(crate) fn value(text: &str) -> Result<String, String> {
    Ok(one_line(text)?.replace('$', "$$"))
}

/// Ninja has no escape for a line break: one would end the statement, and
/// the rest of the text would be read as statements of its own.
fn one_line(text: &str) -> Result<&str, String> {
    if text.contains(['\n', '\r']) {
        Err(format!(
            "error: E-SCHEMA: {text:?} holds a newline, which ninja cannot take"
        ))
    } else {
        Ok(text)
    }
}

/// Arguments as one shell command line inside a ninja value: each word is
/// single-quoted unless it is plainly safe, so a manifest flag reaches the
/// tool as the one argument it was.
pub(crate) fn shell_words(args: &[String]) -> Result<String, String> {
    let words: Vec<String> = args
        .iter()
        .map(|a| {
            let safe = !a.is_empty()
                && a.bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"-_./=:,+@%".contains(&b));
            if safe {
                a.clone()
            } else {
                format!("'{}'", a.replace('\'', r"'\''"))
            }
        })
        .collect();
    value(&words.join(" "))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;

    /// Parse a manifest and give it a real source tree, because `emit` lists the
    /// component directory to expand `sources`.
    fn manifest(text: &str) -> Manifest {
        let mut m = crate::manifest::parse(text).expect("manifest parses");
        let dir = std::env::temp_dir()
            .join("forge-ninja-fixtures")
            .join(&m.layer)
            .join(&m.name);
        fs::create_dir_all(dir.join("src")).expect("fixture src dir");
        fs::write(dir.join("src/main.c"), "int main(void) { return 0; }\n")
            .expect("fixture source");
        m.dir = dir;
        m
    }

    fn build_ninja(components: &[Manifest], target: &str) -> String {
        let mut manifests = BTreeMap::new();
        for m in components {
            manifests.insert(m.name.clone(), m.clone());
        }
        let order: Vec<String> = manifests.keys().cloned().collect();
        emit_for(&manifests, &order, target)
    }

    fn emit_for(manifests: &BTreeMap<String, Manifest>, order: &[String], target: &str) -> String {
        let target = flags::target(target).expect("a table target");
        emit(
            Path::new("/"),
            manifests,
            order,
            target,
            &BTreeMap::new(),
            "llvm-ar",
        )
        .expect("emits")
        .text
    }

    const DYLIB: &str = "name = \"libhello\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                         state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\"]\n\
                         [exports]\nlibs = [\"libhello.dylib\"]\nheaders = [\"include/*.h\"]\n";

    /// Replace the fixture's `kind` and add keys above the first table header,
    /// so the added keys stay top-level instead of landing inside `[exports]`.
    fn with(text: &str, extra: &str) -> String {
        let mut out = String::new();
        let mut inserted = false;
        for line in text.lines() {
            if !inserted && line.starts_with('[') {
                out.push_str(extra);
                inserted = true;
            }
            if !line.trim_start().starts_with("kind =") {
                out.push_str(line);
                out.push('\n');
            }
        }
        if !inserted {
            out.push_str(extra);
        }
        out
    }

    #[test]
    fn dylib_gets_a_bundle_install_name_by_default() {
        let ninja = build_ninja(&[manifest(DYLIB)], "x86_64-graphyx");
        assert!(
            ninja.contains("install_name = @rpath/libhello.dylib"),
            "{ninja}"
        );
        assert!(
            ninja.contains("-dylib -install_name $install_name"),
            "{ninja}"
        );
    }

    #[test]
    fn framework_lands_at_its_apple_path_with_symlinks() {
        let m = manifest(&with(
            &DYLIB.replace("libhello", "Example"),
            "kind = \"framework\"\nframework_version = \"A\"\n",
        ));
        let ninja = build_ninja(&[m], "x86_64-graphyx");
        assert!(
            ninja.contains("build Example/Example.framework/Versions/A/Example: link_framework"),
            "{ninja}"
        );
        assert!(
            ninja.contains("build Example/Example.framework/Versions/Current: symlink"),
            "{ninja}"
        );
        assert!(
            ninja.contains("install_name = @rpath/Example.framework/Versions/A/Example"),
            "{ninja}"
        );
    }

    #[test]
    fn framework_version_defaults_to_a() {
        let text = with(
            &DYLIB.replace("libhello", "Example"),
            "kind = \"framework\"\n",
        );
        let ninja = build_ninja(&[manifest(&text)], "arm64-graphyx");
        assert!(
            ninja.contains("Versions/A/Example: link_framework"),
            "{ninja}"
        );
    }

    #[test]
    fn app_and_kext_get_their_bundle_layouts() {
        let app = manifest(&with(
            &DYLIB.replace("libhello", "prefs"),
            "kind = \"app\"\nbundle_id = \"org.graphyx.prefs\"\n",
        ));
        let kext = manifest(&with(
            &DYLIB.replace("libhello", "hfs"),
            "kind = \"kext\"\nbundle_id = \"org.graphyx.hfs\"\n",
        ));
        let ninja = build_ninja(&[app, kext], "x86_64-graphyx");
        assert!(
            ninja.contains("build prefs/prefs.app/Contents/MacOS/prefs: link_app"),
            "{ninja}"
        );
        assert!(
            ninja.contains("build hfs/hfs.kext/Contents/MacOS/hfs: link_kext"),
            "{ninja}"
        );
        assert!(ninja.contains("ld64 -arch x86_64 -kext"), "{ninja}");
    }

    /// Loads `text` with ninja itself and returns `ninja -t query <target>`,
    /// so a test sees what ninja parsed, not only the text forge wrote.
    /// The gate image installs ninja; a bare macOS host usually has none, and
    /// the two cases that call it need the real binary to answer.
    fn ninja_available() -> bool {
        std::process::Command::new("ninja")
            .arg("--version")
            .output()
            .map(|out| out.status.success())
            .unwrap_or(false)
    }

    fn query(text: &str, target: &str) -> String {
        let dir = std::env::temp_dir().join(format!(
            "forge-ninja-query-{}-{}",
            std::process::id(),
            target.replace('/', "_")
        ));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("build.ninja"), text).unwrap();
        let out = std::process::Command::new("ninja")
            .arg("-C")
            .arg(&dir)
            .args(["-t", "query", target])
            .output()
            .expect("ninja runs");
        fs::remove_dir_all(&dir).ok();
        let said = format!(
            "{}{}",
            String::from_utf8_lossy(&out.stdout),
            String::from_utf8_lossy(&out.stderr)
        );
        assert!(
            out.status.success(),
            "ninja rejects the file: {said}\n{text}"
        );
        said
    }

    /// The plist is copied into the bundle, and the bundle's binary depends
    /// on it, for an app and for a kext.
    #[test]
    fn info_plist_is_copied_into_the_bundle() {
        if !ninja_available() {
            eprintln!("skipped: ninja is not on this host");
            return;
        }
        for (name, kind, ext) in [("prefs", "app", "app"), ("hfs", "kext", "kext")] {
            let m = manifest(&with(
                &DYLIB.replace("libhello", name),
                &format!("kind = \"{kind}\"\ninfo_plist = \"Info.plist\"\n"),
            ));
            let plist = format!("{name}/{name}.{ext}/Contents/Info.plist");
            let ninja = build_ninja(&[m], "x86_64-graphyx");
            assert!(
                ninja.contains(&format!("build {plist}: plist ../../")),
                "{ninja}"
            );
            let binary = format!("{name}/{name}.{ext}/Contents/MacOS/{name}");
            let said = query(&ninja, &binary);
            assert!(said.contains(&format!("    | {plist}\n")), "{said}");
        }
    }

    /// S01 puts the sysroot at `build/<target>/sysroot/`, which is what the
    /// ninja file's own directory is, so the flags name it without `..`.
    #[test]
    fn every_compile_sees_the_sysroot() {
        let ninja = build_ninja(&[manifest(DYLIB)], "arm64-graphyx");
        assert!(ninja.contains("-isysroot sysroot "), "{ninja}");
        assert!(!ninja.contains("../sysroot"), "{ninja}");
    }

    /// S01: a dependent reads a producer's headers and library from the
    /// producer's part of the sysroot, where a stage edge copies them, and
    /// has no path to a component it does not declare.
    #[test]
    fn a_dependent_sees_only_its_declared_deps_in_the_sysroot() {
        if !ninja_available() {
            eprintln!("skipped: ninja is not on this host");
            return;
        }
        let mut manifests = BTreeMap::new();
        for name in ["liba", "libb"] {
            let mut m = manifest(&DYLIB.replace("libhello", name));
            m.exports.headers = vec![String::from("include/**.h")];
            fs::create_dir_all(m.dir.join("include/sub")).unwrap();
            fs::write(m.dir.join(format!("include/sub/{name}.h")), "\n").unwrap();
            manifests.insert(m.name.clone(), m);
        }
        let app = manifest(
            "name = \"app\"\nlayer = \"apps\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\n\
             kind = \"executable\"\nsources = [\"src/*.c\"]\n[deps]\ninternal = [\"liba\"]\n",
        );
        manifests.insert(app.name.clone(), app);
        let order = ["liba", "libb", "app"].map(String::from);
        let ninja = emit_for(&manifests, &order, "x86_64-graphyx");
        assert!(
            ninja.contains("build sysroot/liba/usr/include/sub/liba.h: stage /"),
            "{ninja}"
        );
        assert!(
            ninja.contains("build app/src_main.c.o: cc ")
                && ninja.contains("  includes = -isystem sysroot/liba/usr/include\n"),
            "{ninja}"
        );
        assert!(!ninja.contains("sysroot/usr/include"), "{ninja}");
        let object = query(&ninja, "app/src_main.c.o");
        assert!(
            object.contains("    || sysroot/liba/usr/include/sub/liba.h\n"),
            "{object}"
        );
        assert!(!object.contains("libb"), "{object}");
        let link = query(&ninja, "app/app");
        assert!(
            link.contains("    sysroot/liba/usr/lib/liba.dylib\n"),
            "{link}"
        );
        let staged = query(&ninja, "sysroot/liba/usr/lib/liba.dylib");
        assert!(staged.contains("    liba/liba.dylib\n"), "{staged}");
    }

    fn emit_err(manifests: &BTreeMap<String, Manifest>, order: &[&str]) -> String {
        emit_ok(manifests, order).err().expect("refused")
    }

    fn emit_ok(manifests: &BTreeMap<String, Manifest>, order: &[&str]) -> Result<Emitted, String> {
        let order: Vec<String> = order.iter().map(|n| n.to_string()).collect();
        let target = flags::target("x86_64-graphyx").unwrap();
        emit(
            Path::new("/"),
            manifests,
            &order,
            target,
            &BTreeMap::new(),
            "llvm-ar",
        )
    }

    /// Two exported headers that would land on one sysroot path are a
    /// manifest error, not a ninja file with two edges for one output.
    #[test]
    fn two_headers_for_one_sysroot_path_are_refused() {
        let mut m = manifest(&DYLIB.replace("libhello", "libsame"));
        fs::create_dir_all(m.dir.join("include")).unwrap();
        for file in ["include/same.h", "same.h"] {
            fs::write(m.dir.join(file), "\n").unwrap();
        }
        m.exports.headers = vec![String::from("include/*.h"), String::from("*.h")];
        let manifests = BTreeMap::from([(m.name.clone(), m)]);
        let err = emit_err(&manifests, &["libsame"]);
        assert!(
            err.contains("E-SCHEMA") && err.contains("sysroot/libsame/usr/include/same.h"),
            "{err}"
        );
    }

    /// S01's `dispatch/**.h`: an exported header keeps its path under the
    /// component's sources, so a dependent's `<dispatch/d.h>` finds it, and
    /// only a leading `include/` is dropped. The component itself reads it
    /// from the directory that path starts in.
    #[test]
    fn an_export_keeps_its_path_under_the_sources() {
        let mut m = manifest(&DYLIB.replace("libhello", "libdispatch"));
        fs::create_dir_all(m.dir.join("dispatch")).unwrap();
        fs::write(m.dir.join("dispatch/d.h"), "\n").unwrap();
        m.exports.headers = vec![String::from("dispatch/**.h")];
        let dir = m.dir.display().to_string();
        let ninja = build_ninja(&[m], "x86_64-graphyx");
        assert!(
            ninja.contains(&format!(
                "build sysroot/libdispatch/usr/include/dispatch/d.h: stage {dir}/dispatch/d.h\n"
            )),
            "{ninja}"
        );
        assert!(
            ninja.contains(&format!("  includes = -I{dir}\n")),
            "{ninja}"
        );
    }

    /// A dependent links a dep's staged library; a dep of a kind with no
    /// library gives headers only; a framework or a `.tbd` stub, which need
    /// the SDK (S03), stops the build rather than being left out of the link.
    #[test]
    fn a_dep_is_linked_or_refused_by_kind() {
        let user = || {
            manifest(
                "name = \"app\"\nlayer = \"apps\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\n\
                 kind = \"executable\"\nsources = [\"src/*.c\"]\n[deps]\ninternal = [\"dep\"]\n",
            )
        };
        let mut tool = manifest(&DYLIB.replace("libhello", "dep"));
        tool.kind = String::from("executable");
        fs::create_dir_all(tool.dir.join("include")).unwrap();
        fs::write(tool.dir.join("include/dep.h"), "\n").unwrap();
        let manifests = BTreeMap::from([
            (String::from("dep"), tool.clone()),
            (String::from("app"), user()),
        ]);
        let ninja = emit_for(
            &manifests,
            &["dep", "app"].map(String::from),
            "x86_64-graphyx",
        );
        assert!(
            ninja.contains("  includes = -isystem sysroot/dep/usr/include\n"),
            "{ninja}"
        );
        assert!(
            ninja.contains("build app/app: link_executable app/src_main.c.o \n"),
            "{ninja}"
        );

        // A framework is linked by its binary, staged where it is installed.
        let mut framework = tool.clone();
        framework.kind = String::from("framework");
        framework.install_name =
            String::from("/System/Library/PrivateFrameworks/dep.framework/Versions/A/dep");
        let manifests = BTreeMap::from([
            (String::from("dep"), framework),
            (String::from("app"), user()),
        ]);
        let ninja = emit_for(
            &manifests,
            &["dep", "app"].map(String::from),
            "x86_64-graphyx",
        );
        let staged = "sysroot/dep/System/Library/PrivateFrameworks/dep.framework";
        for want in [
            format!("build {staged}/Versions/A/dep: stage dep/dep.framework/Versions/A/dep\n"),
            format!("build {staged}/dep: symlink {staged}/Versions/Current\n"),
            format!("app/src_main.c.o {staged}/Versions/A/dep"),
        ] {
            assert!(ninja.contains(&want), "missing {want:?} in:\n{ninja}");
        }

        let mut stub = tool;
        stub.kind = String::from("dylib");
        stub.exports.libs = vec![String::from("libdep.tbd")];
        let manifests =
            BTreeMap::from([(String::from("dep"), stub), (String::from("app"), user())]);
        let err = emit_err(&manifests, &["dep", "app"]);
        assert!(
            err.contains("E-NOT-BUILT S03") && err.contains("libdep.tbd"),
            "{err}"
        );
    }

    /// A newline in a path would end the ninja statement and start one the
    /// file name chose.
    #[test]
    fn a_newline_in_a_source_path_is_refused() {
        let dir = std::env::temp_dir().join(format!("forge-ninja-nl-{}", std::process::id()));
        fs::create_dir_all(dir.join("src")).unwrap();
        fs::write(dir.join("src/a\nbuild x: phony.c"), "\n").unwrap();
        let mut m = manifest(DYLIB);
        m.dir = dir.clone();
        let manifests = BTreeMap::from([(m.name.clone(), m)]);
        let target = flags::target("x86_64-graphyx").unwrap();
        let result = emit(
            Path::new("/"),
            &manifests,
            &[String::from("libhello")],
            target,
            &BTreeMap::new(),
            "llvm-ar",
        );
        fs::remove_dir_all(&dir).ok();
        let err = result.err().expect("refused");
        assert!(err.contains("E-SCHEMA") && err.contains("newline"), "{err}");
    }

    #[test]
    fn a_stub_is_linked_by_name_and_an_artifact_by_path() {
        let stub = manifest(DYLIB);
        let mut with_stub = stub.clone();
        with_stub.exports.libs = vec![String::from("libhello.tbd")];
        assert_eq!(link_input(&with_stub), "-lhello");
        assert_eq!(link_input(&stub), "sysroot/libhello/usr/lib/libhello.dylib");
    }

    #[test]
    fn install_path_moves_the_staged_library() {
        let mut m = manifest(DYLIB);
        assert_eq!(staged_lib(&m), "sysroot/libhello/usr/lib/libhello.dylib");
        m.install_path = String::from("/usr/lib/system");
        assert_eq!(
            staged_lib(&m),
            "sysroot/libhello/usr/lib/system/libhello.dylib"
        );
    }

    #[test]
    fn host_executables_link_with_the_host_driver() {
        let mut tool = manifest(&DYLIB.replace("libhello", "prefs"));
        tool.kind = String::from("executable");
        let ninja = build_ninja(&[tool], "host");
        assert!(
            ninja.contains("build prefs/prefs: link_executable"),
            "{ninja}"
        );
        assert!(ninja.contains("command = clang -fuse-ld=lld"), "{ninja}");
        assert!(!ninja.contains("-nostdinc"), "{ninja}");
    }

    /// ADR-760: each compile for a Darwin target names the component's level
    /// once, a file with a level of its own names that one, and a target
    /// forge gives no level has none.
    #[test]
    fn each_compile_names_the_components_level_once() {
        let m = manifest(DYLIB);
        let size = build_ninja(std::slice::from_ref(&m), "x86_64-graphyx");
        assert!(
            size.contains("-fblocks $optimize -MD -MF $out.d $includes $cflags -c $in -o $out\n"),
            "{size}"
        );
        assert!(size.contains("  optimize = -Os\n"), "{size}");
        assert!(!size.contains("-fno-builtin -Os"), "{size}");

        let mut speed = m.clone();
        speed.optimize = String::from("speed");
        let text = build_ninja(std::slice::from_ref(&speed), "arm64-graphyx");
        assert!(text.contains("  optimize = -O2\n"), "{text}");
        assert!(!text.contains("-Os"), "{text}");

        speed.file_flags.push(crate::manifest::FileFlags {
            files: vec![String::from("src/main.c")],
            cflags: Vec::new(),
            optimize: String::from("fastest"),
        });
        let text = build_ninja(std::slice::from_ref(&speed), "arm64-graphyx");
        assert!(text.contains("  optimize = -O3\n"), "{text}");
        assert!(
            !text.contains("-O2") && !text.contains("cflags ="),
            "{text}"
        );

        let mut tool = manifest(&DYLIB.replace("libhello", "prefs"));
        tool.kind = String::from("executable");
        tool.optimize = String::from("speed");
        let host = build_ninja(&[tool], "host");
        assert!(!host.contains("optimize"), "{host}");
    }

    /// What `forge flags` reads: one record a compile, with the level and the
    /// words of the manifest.
    #[test]
    fn the_compiles_of_a_component_are_recorded() {
        let mut m = manifest(DYLIB);
        m.optimize = String::from("speed");
        m.deps.internal.push(String::from("nothing-that-exists"));
        m.flags.insert(
            String::from("x86_64-graphyx"),
            crate::manifest::Flags {
                cflags: vec![String::from("-DX=1"), String::from("-mno-red-zone")],
                ldflags: Vec::new(),
                sources: Vec::new(),
            },
        );
        let mut manifests = BTreeMap::new();
        manifests.insert(m.name.clone(), m);
        let target = flags::target("x86_64-graphyx").unwrap();
        let found = compiles(
            Path::new("/"),
            &manifests,
            "libhello",
            target,
            &BTreeMap::new(),
        )
        .expect("a component is taken alone, whatever it depends on");
        assert_eq!(found.len(), 1);
        assert_eq!(found[0].component, "libhello");
        assert_eq!(found[0].rule, "cc");
        assert_eq!(found[0].source, "src/main.c");
        assert_eq!(found[0].optimize, "-O2");
        assert_eq!(found[0].cflags, ["-DX=1", "-mno-red-zone"]);
    }

    /// `[flags.<target>]` reaches only that target's edges, each flag as one
    /// shell word.
    #[test]
    fn per_target_flags_are_appended_to_their_target_only() {
        let mut m = manifest(DYLIB);
        m.flags.insert(
            String::from("x86_64-graphyx"),
            crate::manifest::Flags {
                cflags: vec![String::from("-DX=1"), String::from("-DMSG=a b")],
                ldflags: vec![String::from("-dead_strip")],
                sources: Vec::new(),
            },
        );
        let x86 = build_ninja(std::slice::from_ref(&m), "x86_64-graphyx");
        assert!(x86.contains("  cflags = -DX=1 '-DMSG=a b'\n"), "{x86}");
        assert!(x86.contains("  ldflags = -dead_strip\n"), "{x86}");
        assert!(x86.contains("$includes $cflags -c $in"), "{x86}");
        assert!(x86.contains("$link_flags $ldflags"), "{x86}");
        let arm = build_ninja(&[m], "arm64-graphyx");
        assert!(
            !arm.contains("-DX=1") && !arm.contains("-dead_strip"),
            "{arm}"
        );
    }

    /// `sources` are globs under `source_root` when it is set, and the
    /// component's exported headers are found there too.
    /// A data component with an install list and a generate step, in a tree
    /// of its own: the list, a header, a script and a source to generate from.
    fn install_fixture(
        tag: &str,
        list: &str,
        extra: &str,
    ) -> (PathBuf, BTreeMap<String, Manifest>) {
        let tree = std::env::temp_dir().join(format!("forge-ninja-{tag}-{}", std::process::id()));
        fs::create_dir_all(tree.join("Libraries/hdrs/bsd/sys")).unwrap();
        fs::create_dir_all(tree.join("Libraries/hdrs/include/os")).unwrap();
        fs::create_dir_all(tree.join("Manifests/hdrs")).unwrap();
        fs::write(
            tree.join("Libraries/hdrs/bsd/sys/a.h"),
            "#ifdef KERNEL\n#endif\n",
        )
        .unwrap();
        fs::write(tree.join("Libraries/hdrs/include/b.h"), "\n").unwrap();
        fs::write(tree.join("Libraries/hdrs/include/os/c.h"), "\n").unwrap();
        fs::write(tree.join("Libraries/hdrs/make.sh"), "\n").unwrap();
        fs::write(tree.join("Manifests/hdrs/list.txt"), list).unwrap();
        let mut m = crate::manifest::parse(&format!(
            "name = \"hdrs\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"data\"\nsources = []\n\
             source_root = \"Libraries/hdrs\"\n\
             install_list = \"Manifests/hdrs/list.txt\"\n{extra}"
        ))
        .unwrap();
        m.dir = PathBuf::from("Manifests/hdrs");
        let mut manifests = BTreeMap::new();
        manifests.insert(m.name.clone(), m);
        (tree, manifests)
    }

    fn emit_fixture(
        tree: &Path,
        manifests: &BTreeMap<String, Manifest>,
        target: &str,
    ) -> Result<Emitted, String> {
        emit(
            tree,
            manifests,
            &[String::from("hdrs")],
            flags::target(target).unwrap(),
            &BTreeMap::new(),
            "llvm-ar",
        )
    }

    const GENERATE: &str = "[[generate]]\noutputs = [\"sys/g.h\"]\ninputs = [\"make.sh\"]\n\
                            argv = [\"sh\", \"$in\", \"$src/bsd\", \"$out\"]\n";

    #[test]
    fn an_install_list_stages_copies_unifdef_output_and_generated_files() {
        let (tree, manifests) = install_fixture(
            "install",
            "set user -UKERNEL -DA=1\n\
             * user usr/include/sys/a.h bsd/sys/a.h\n\
             * - usr/local/include include/**.h\n\
             arm64 - usr/include/arm/b.h include/b.h\n\
             * - usr/include/sys/g.h gen:sys/g.h\n\
             strip //B //E\n\
             * user usr/include/sys/s.h bsd/sys/a.h\n",
            GENERATE,
        );
        let x86 = emit_fixture(&tree, &manifests, "x86_64-graphyx")
            .unwrap()
            .text;
        let arm = emit_fixture(&tree, &manifests, "arm64-graphyx")
            .unwrap()
            .text;
        fs::remove_dir_all(&tree).ok();
        for line in [
            "rule unifdef\n  command = unifdef -x 2 $flags -o $out $in\n",
            "build hdrs/gen/sys/g.h: generate ../../Libraries/hdrs/make.sh | \
             ../../Libraries/hdrs/bsd ../../Libraries/hdrs/bsd/sys \
             ../../Libraries/hdrs/bsd/sys/a.h\n  \
             argv = sh ../../Libraries/hdrs/make.sh ../../Libraries/hdrs/bsd hdrs/gen/sys/g.h\n  \
             restat = 1\n",
            "build hdrs/unifdef/usr/include/sys/a.h: unifdef ../../Libraries/hdrs/bsd/sys/a.h\n  \
             flags = -UKERNEL -DA=1\n\
             build sysroot/hdrs/usr/include/sys/a.h: stage hdrs/unifdef/usr/include/sys/a.h\n",
            "build sysroot/hdrs/usr/local/include/b.h: stage ../../Libraries/hdrs/include/b.h\n",
            "build sysroot/hdrs/usr/local/include/os/c.h: stage ../../Libraries/hdrs/include/os/c.h\n",
            "build sysroot/hdrs/usr/include/sys/g.h: stage hdrs/gen/sys/g.h\n",
            // After a strip line a file is stripped first, then unifdef'd.
            "build hdrs/strip/usr/include/sys/s.h: strip ../../Libraries/hdrs/bsd/sys/a.h | $forge\n  \
             marks = //B //E\n\
             build hdrs/unifdef/usr/include/sys/s.h: unifdef hdrs/strip/usr/include/sys/s.h\n  \
             flags = -UKERNEL -DA=1\n\
             build sysroot/hdrs/usr/include/sys/s.h: stage hdrs/unifdef/usr/include/sys/s.h\n",
        ] {
            assert!(x86.contains(line), "missing {line:?} in {x86}");
        }
        // A row for another architecture stages nothing here.
        assert!(!x86.contains("usr/include/arm/b.h"), "{x86}");
        assert!(
            arm.contains(
                "build sysroot/hdrs/usr/include/arm/b.h: stage ../../Libraries/hdrs/include/b.h\n"
            ),
            "{arm}"
        );
    }

    #[test]
    fn an_install_list_that_names_nothing_or_lands_twice_is_refused() {
        for (list, extra, why) in [
            (
                "* - usr/include/x.h bsd/sys/missing.h\n",
                "",
                "names no file",
            ),
            ("* - usr/include include/*.c\n", "", "names no file"),
            (
                "* - usr/include/g.h gen:sys/g.h\n",
                "",
                "no generate step writes",
            ),
            (
                "* - usr/include/b.h include/b.h\n* - usr/include include/*.h\n",
                "",
                "two installs land on sysroot/hdrs/usr/include/b.h",
            ),
            ("* user usr/include/b.h include/b.h\n", "", "is not defined"),
        ] {
            let (tree, manifests) = install_fixture("refuse", list, extra);
            let err = emit_fixture(&tree, &manifests, "x86_64-graphyx")
                .err()
                .expect("refused");
            fs::remove_dir_all(&tree).ok();
            assert!(err.contains("E-SCHEMA") && err.contains(why), "{err}");
        }
    }

    #[test]
    fn a_generated_source_is_compiled_and_every_compile_waits_for_the_generator() {
        let tree = std::env::temp_dir().join(format!("forge-ninja-gensrc-{}", std::process::id()));
        fs::create_dir_all(tree.join("Libraries/libg/src")).unwrap();
        fs::write(tree.join("Libraries/libg/src/x.c"), "int x;\n").unwrap();
        fs::write(tree.join("Libraries/libg/master"), "\n").unwrap();
        let mut m = crate::manifest::parse(
            "name = \"libg\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\"]\n\
             source_root = \"Libraries/libg\"\n\
             [[generate]]\noutputs = [\"stubs.s\", \"nums.h\"]\ninputs = [\"master\"]\n\
             tool = \"forge\"\nargv = [\"stubs\", \"$in\", \"$gen\"]\n\
             [[generate]]\noutputs = [\"nums2.h\"]\ninputs = [\"master\", \"gen:nums.h\"]\n\
             argv = [\"filter\", \"$in\", \"$out\"]\n\
             [[generate]]\noutputs = [\"own.h\"]\ntool = \"forge\"\n\
             argv = [\"stage\", \"$tree/Manifests/libg/own.h\", \"$out\"]\n",
        )
        .unwrap();
        m.dir = PathBuf::from("Manifests/libg");
        let mut manifests = BTreeMap::new();
        manifests.insert(m.name.clone(), m);
        let target = flags::target("x86_64-graphyx").unwrap();
        let ninja = emit(
            &tree,
            &manifests,
            &[String::from("libg")],
            target,
            &BTreeMap::new(),
            "llvm-ar",
        )
        .unwrap()
        .text;
        fs::remove_dir_all(&tree).ok();
        for line in [
            "build libg/gen/stubs.s libg/gen/nums.h: generate ../../Libraries/libg/master | $forge\n  \
             argv = $forge stubs ../../Libraries/libg/master libg/gen\n",
            "build libg/gen/nums2.h: generate ../../Libraries/libg/master libg/gen/nums.h\n  \
             argv = filter ../../Libraries/libg/master libg/gen/nums.h libg/gen/nums2.h\n",
            "build libg/gen/own.h: generate  | ../../Manifests/libg/own.h $forge\n",
            "build libg/gen/stubs.s.o: ascpp libg/gen/stubs.s || libg/gen/stubs.s libg/gen/nums.h libg/gen/nums2.h libg/gen/own.h\n",
            "build libg/src_x.c.o: cc ../../Libraries/libg/src/x.c || libg/gen/stubs.s libg/gen/nums.h libg/gen/nums2.h libg/gen/own.h\n",
            " -Ilibg/gen\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
        assert!(
            ninja.contains("libg/src_x.c.o libg/gen/stubs.s.o")
                || ninja.contains("libg/gen/stubs.s.o libg/src_x.c.o"),
            "the generated object is linked: {ninja}"
        );
    }

    /// A directory argument makes the directory, those below it and every file
    /// in them inputs of the step, in order; a search path does not.
    #[test]
    fn a_directory_argument_is_an_input_with_everything_below_it() {
        let (tree, manifests) = install_fixture(
            "gendir",
            "* - usr/include/b.h include/b.h\n",
            "[[generate]]\noutputs = [\"plists\"]\ntool = \"forge\"\n\
             argv = [\"stage\", \"$tree/Tests/plists\", \"$out\"]\n\
             [[generate]]\noutputs = [\"d.h\"]\n\
             argv = [\"mig\", \"-I$tree/Tests/plists\", \"$out\"]\n",
        );
        fs::create_dir_all(tree.join("Tests/plists/sub/empty")).unwrap();
        for file in ["b.plist", "a b.plist", "sub/c.plist"] {
            fs::write(tree.join("Tests/plists").join(file), "\n").unwrap();
        }
        let ninja = emit_fixture(&tree, &manifests, "x86_64-graphyx");
        fs::remove_dir_all(&tree).ok();
        let ninja = ninja.unwrap().text;
        for line in [
            "build hdrs/gen/plists: generate  | ../../Tests/plists \
             ../../Tests/plists/a$ b.plist ../../Tests/plists/b.plist \
             ../../Tests/plists/sub ../../Tests/plists/sub/c.plist \
             ../../Tests/plists/sub/empty $forge\n  \
             argv = $forge stage ../../Tests/plists hdrs/gen/plists\n  restat = 1\n",
            "build hdrs/gen/d.h: generate \n  argv = mig -I../../Tests/plists hdrs/gen/d.h\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
    }

    /// A directory of the component's own sources, named as an input or as
    /// `$src/<dir>`, is an input with everything below it as well: a file added
    /// two levels down changes no date the step would otherwise look at.
    #[test]
    fn a_source_directory_is_an_input_with_everything_below_it() {
        let (tree, manifests) = install_fixture(
            "gensrcdir",
            "* - usr/include/b.h include/b.h\n",
            "[[generate]]\noutputs = [\"staged\"]\ninputs = [\"bsd\"]\ntool = \"forge\"\n\
             argv = [\"stage\", \"$in\", \"$out\"]\n\
             [[generate]]\noutputs = [\"e.h\"]\n\
             argv = [\"sh\", \"$src/include\", \"-I$src/bsd\", \"$out\"]\n",
        );
        let ninja = emit_fixture(&tree, &manifests, "x86_64-graphyx");
        fs::remove_dir_all(&tree).ok();
        let ninja = ninja.unwrap().text;
        for line in [
            "build hdrs/gen/staged: generate ../../Libraries/hdrs/bsd | \
             ../../Libraries/hdrs/bsd/sys ../../Libraries/hdrs/bsd/sys/a.h $forge\n  \
             argv = $forge stage ../../Libraries/hdrs/bsd hdrs/gen/staged\n  restat = 1\n",
            "build hdrs/gen/e.h: generate  | ../../Libraries/hdrs/include \
             ../../Libraries/hdrs/include/b.h ../../Libraries/hdrs/include/os \
             ../../Libraries/hdrs/include/os/c.h\n  \
             argv = sh ../../Libraries/hdrs/include -I../../Libraries/hdrs/bsd hdrs/gen/e.h\n  \
             restat = 1\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
    }

    /// A dependent finds an install-list component's `usr/include` like an
    /// exporter's, and waits for what it stages.
    #[test]
    fn a_dependent_sees_and_waits_for_an_install_list() {
        let (tree, mut manifests) =
            install_fixture("dependent", "* - usr/include/b.h include/b.h\n", "");
        fs::create_dir_all(tree.join("Libraries/libuser/src")).unwrap();
        fs::write(tree.join("Libraries/libuser/src/u.c"), "int u;\n").unwrap();
        let mut user = crate::manifest::parse(
            "name = \"libuser\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\"]\n\
             source_root = \"Libraries/libuser\"\ndeps.internal = [\"hdrs\"]\n",
        )
        .unwrap();
        user.dir = PathBuf::from("Manifests/libuser");
        manifests.insert(user.name.clone(), user);
        let ninja = emit(
            &tree,
            &manifests,
            &[String::from("hdrs"), String::from("libuser")],
            flags::target("x86_64-graphyx").unwrap(),
            &BTreeMap::new(),
            "llvm-ar",
        )
        .unwrap()
        .text;
        fs::remove_dir_all(&tree).ok();
        assert!(
            ninja.contains(
                "build libuser/src_u.c.o: cc ../../Libraries/libuser/src/u.c || sysroot/hdrs/usr/include/b.h\n  \
                 includes = -isystem sysroot/hdrs/usr/include\n"
            ),
            "{ninja}"
        );
    }

    /// A dependency that stages libc++ headers gives the dependent c++/v1 and
    /// then clang's own include directory ahead of sysroot/<dep>/usr/include,
    /// the order Apple's clang searches. Without C++ headers nothing changes.
    #[test]
    fn a_cxx_dependency_searches_cxx_and_clang_headers_before_the_c_headers() {
        let (tree, mut manifests) = install_fixture(
            "cxx",
            "* - usr/include/c++/v1/vector include/b.h\n\
             * - usr/include/c++/v1/__config include/os/c.h\n",
            "",
        );
        fs::create_dir_all(tree.join("Libraries/libuser/src")).unwrap();
        fs::write(tree.join("Libraries/libuser/src/u.cpp"), "int u;\n").unwrap();
        let mut user = crate::manifest::parse(
            "name = \"libuser\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.cpp\"]\n\
             source_root = \"Libraries/libuser\"\ndeps.internal = [\"hdrs\"]\n",
        )
        .unwrap();
        user.dir = PathBuf::from("Manifests/libuser");
        manifests.insert(user.name.clone(), user);
        let ninja = emit(
            &tree,
            &manifests,
            &[String::from("hdrs"), String::from("libuser")],
            flags::target("x86_64-graphyx").unwrap(),
            &BTreeMap::new(),
            "llvm-ar",
        )
        .unwrap()
        .text;
        fs::remove_dir_all(&tree).ok();
        assert!(
            ninja.contains(
                "  includes = -isystem sysroot/hdrs/usr/include/c++/v1 -nostdinc++ \
                 -isystem sysroot/hdrs/usr/include\n"
            ),
            "{ninja}"
        );
    }

    /// Two dependencies that stage parts of one framework are searched as one
    /// framework directory, since clang does not look past the first copy of
    /// a framework; the same header from both is an error.
    #[test]
    fn parts_of_one_framework_from_two_dependencies_are_merged() {
        let merged = |tag: &str, second: &str| {
            let (tree, mut manifests) = install_fixture(
                tag,
                "* - System/Library/Frameworks/K.framework/Headers/b.h include/b.h\n",
                "",
            );
            let mut other = manifests["hdrs"].clone();
            other.name = String::from("more");
            other.dir = PathBuf::from("Manifests/more");
            other.install_list = String::from("Manifests/more/list.txt");
            fs::create_dir_all(tree.join("Manifests/more")).unwrap();
            fs::write(tree.join("Manifests/more/list.txt"), second).unwrap();
            manifests.insert(other.name.clone(), other);
            fs::create_dir_all(tree.join("Libraries/libuser")).unwrap();
            fs::write(tree.join("Libraries/libuser/u.c"), "int u;\n").unwrap();
            let mut user = crate::manifest::parse(
                "name = \"libuser\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = [\"u.c\"]\n\
                 source_root = \"Libraries/libuser\"\ndeps.internal = [\"hdrs\", \"more\"]\n",
            )
            .unwrap();
            user.dir = PathBuf::from("Manifests/libuser");
            manifests.insert(user.name.clone(), user);
            let emitted = emit(
                &tree,
                &manifests,
                &[
                    String::from("hdrs"),
                    String::from("more"),
                    String::from("libuser"),
                ],
                flags::target("x86_64-graphyx").unwrap(),
                &BTreeMap::new(),
                "llvm-ar",
            );
            fs::remove_dir_all(&tree).ok();
            emitted.map(|e| e.text)
        };
        let ninja = merged(
            "merged",
            "* - System/Library/Frameworks/K.framework/Headers/sub/c.h include/os/c.h\n",
        )
        .unwrap();
        for line in [
            "build libuser/frameworks/K.framework/Headers/b.h: stage \
             sysroot/hdrs/System/Library/Frameworks/K.framework/Headers/b.h\n",
            "build libuser/frameworks/K.framework/Headers/sub/c.h: stage \
             sysroot/more/System/Library/Frameworks/K.framework/Headers/sub/c.h\n",
            " -iframework libuser/frameworks\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
        assert!(!ninja.contains("-iframework sysroot/"), "{ninja}");
        // A private framework is found as a public one is.
        let ninja = merged(
            "private",
            "* - System/Library/PrivateFrameworks/P.framework/PrivateHeaders/sub/c.h include/os/c.h\n",
        )
        .unwrap();
        for line in [
            "build libuser/frameworks/K.framework/Headers/b.h: stage \
             sysroot/hdrs/System/Library/Frameworks/K.framework/Headers/b.h\n",
            "build libuser/frameworks/P.framework/PrivateHeaders/sub/c.h: stage \
             sysroot/more/System/Library/PrivateFrameworks/P.framework/PrivateHeaders/sub/c.h\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
        let clash = merged(
            "clash",
            "* - System/Library/Frameworks/K.framework/Headers/b.h include/b.h\n",
        )
        .map(|_| ())
        .expect_err("the same header from two dependencies");
        assert!(clash.contains("E-FRAMEWORK-CLASH"), "{clash}");
    }

    /// A system library's manifest: its own header directories, what its
    /// dependencies stage for the system ahead of their public headers, a
    /// flag for some files only, and a `.s` file through the preprocessor.
    #[test]
    fn a_system_library_gets_its_search_path_and_per_file_flags() {
        let system = |tag: &str, flagged: &str| {
            let (tree, mut manifests) = install_fixture(
                tag,
                "* - usr/include/b.h include/b.h\n\
                     * - System/Library/Frameworks/K.framework/Headers/c.h include/os/c.h\n",
                "",
            );
            fs::create_dir_all(tree.join("Libraries/libuser/src/inc")).unwrap();
            fs::write(tree.join("Libraries/libuser/src/u.c"), "int u;\n").unwrap();
            fs::write(tree.join("Libraries/libuser/src/v.c"), "int v;\n").unwrap();
            fs::write(tree.join("Libraries/libuser/src/a.s"), "\n").unwrap();
            let mut user = crate::manifest::parse(&format!(
                "name = \"libuser\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\", \"src/*.s\"]\n\
                 source_root = \"Libraries/libuser\"\ninclude_dirs = [\"src/inc\"]\n\
                 private_headers = true\ndeps.internal = [\"hdrs\"]\n\
                 [flags.x86_64-graphyx]\ncflags = [\"-g\"]\n\
                 [[file_flags]]\nfiles = [\"{flagged}\"]\ncflags = [\"-fno-builtin\"]\n"
            ))
            .unwrap();
            user.dir = PathBuf::from("Manifests/libuser");
            manifests.insert(user.name.clone(), user);
            let emitted = emit(
                &tree,
                &manifests,
                &[String::from("hdrs"), String::from("libuser")],
                flags::target("x86_64-graphyx").unwrap(),
                &BTreeMap::new(),
                "llvm-ar",
            );
            fs::remove_dir_all(&tree).ok();
            emitted.map(|e| e.text)
        };
        let ninja = system("system", "src/u.c").unwrap();
        let waits = "sysroot/hdrs/usr/include/b.h \
                     sysroot/hdrs/System/Library/Frameworks/K.framework/Headers/c.h";
        let includes = "includes = -I../../Libraries/libuser/src/inc \
                        -isystem sysroot/hdrs/System/Library/Frameworks/System.framework/PrivateHeaders \
                        -isystem sysroot/hdrs/usr/local/include -isystem sysroot/hdrs/usr/include \
                        -iframework sysroot/hdrs/System/Library/Frameworks\n";
        for line in [
            format!("build libuser/src_u.c.o: cc ../../Libraries/libuser/src/u.c || {waits}\n  {includes}  optimize = -Os\n  cflags = -g -fno-builtin\n"),
            format!("build libuser/src_v.c.o: cc ../../Libraries/libuser/src/v.c || {waits}\n  {includes}  optimize = -Os\n  cflags = -g\n"),
            format!("build libuser/src_a.s.o: ascpp ../../Libraries/libuser/src/a.s || {waits}\n  {includes}  optimize = -Os\n  cflags = -g\n"),
            String::from("-fblocks $optimize -x assembler-with-cpp -MD -MF $out.d $includes $cflags -c $in -o $out\n"),
        ] {
            assert!(ninja.contains(&line), "missing {line:?} in {ninja}");
        }
        let err = system("system-unused", "src/none.c").unwrap_err();
        assert!(
            err.contains("E-SCHEMA") && err.contains("file_flags for src/none.c matches no source"),
            "{err}"
        );
    }

    #[test]
    fn sources_are_read_under_source_root() {
        let tree = std::env::temp_dir().join(format!("forge-ninja-root-{}", std::process::id()));
        fs::create_dir_all(tree.join("Kernel/libx")).unwrap();
        fs::create_dir_all(tree.join("Kernel/upstream/src")).unwrap();
        fs::create_dir_all(tree.join("Kernel/upstream/include")).unwrap();
        fs::write(tree.join("Kernel/upstream/src/x.c"), "int x;\n").unwrap();
        let mut m = crate::manifest::parse(
            &DYLIB.replace("[exports]", "source_root = \"Kernel/upstream\"\n[exports]"),
        )
        .unwrap();
        m.dir = PathBuf::from("Kernel/libx");
        m.sources = vec![String::from("src/*.c")];
        let mut manifests = BTreeMap::new();
        manifests.insert(m.name.clone(), m);
        let target = flags::target("x86_64-graphyx").unwrap();
        let ninja = emit(
            &tree,
            &manifests,
            &[String::from("libhello")],
            target,
            &BTreeMap::new(),
            "llvm-ar",
        )
        .unwrap()
        .text;
        assert!(
            ninja.contains("build libhello/src_x.c.o: cc ../../Kernel/upstream/src/x.c"),
            "{ninja}"
        );
        assert!(ninja.contains("-I../../Kernel/upstream/include"), "{ninja}");
        fs::remove_dir_all(&tree).ok();
    }

    /// A target's own `sources` are compiled for that target alone, after
    /// the component's.
    #[test]
    fn per_target_sources_are_compiled_for_their_target_only() {
        let tree = std::env::temp_dir().join(format!("forge-ninja-perarch-{}", std::process::id()));
        fs::create_dir_all(tree.join("Kernel/upstream/src/x86_64")).unwrap();
        fs::create_dir_all(tree.join("Kernel/upstream/src/arm64")).unwrap();
        fs::write(tree.join("Kernel/upstream/src/c.c"), "int c;\n").unwrap();
        fs::write(tree.join("Kernel/upstream/src/x86_64/a.s"), "\n").unwrap();
        fs::write(tree.join("Kernel/upstream/src/arm64/a.s"), "\n").unwrap();
        let mut m = crate::manifest::parse(&DYLIB.replace(
            "[exports]",
            "source_root = \"Kernel/upstream\"\n\
             [flags.x86_64-graphyx]\nsources = [\"src/x86_64/*.s\"]\n\
             [flags.arm64-graphyx]\nsources = [\"src/arm64/*.s\"]\n[exports]",
        ))
        .unwrap();
        m.dir = PathBuf::from("Kernel/libx");
        m.sources = vec![String::from("src/*.c")];
        assert_eq!(m.all_sources().count(), 3);
        let mut manifests = BTreeMap::new();
        manifests.insert(m.name.clone(), m);
        for (target, own, other) in [
            ("x86_64-graphyx", "x86_64", "arm64"),
            ("arm64-graphyx", "arm64", "x86_64"),
        ] {
            let ninja = emit(
                &tree,
                &manifests,
                &[String::from("libhello")],
                flags::target(target).unwrap(),
                &BTreeMap::new(),
                "llvm-ar",
            )
            .unwrap()
            .text;
            assert!(ninja.contains("src_c.c.o: cc"), "{ninja}");
            assert!(
                ninja.contains(&format!("src_{own}_a.s.o: ascpp")),
                "{ninja}"
            );
            assert!(!ninja.contains(&format!("src_{other}_a.s.o")), "{ninja}");
        }
        fs::remove_dir_all(&tree).ok();
    }

    /// `.defs` go through mig and `.y` through byacc; their output is compiled
    /// and every compile of the component waits for the generated headers.
    /// mig takes `-I` only: system directories become `-I` ones in order,
    /// and framework directories are dropped.
    #[test]
    fn mig_gets_its_search_path_as_i_flags() {
        assert_eq!(
            mig_includes(
                "-Isrc/a -isystem sysroot/x/usr/include -iframework sysroot/x/F -isystem s/y"
            ),
            "-Isrc/a -Isysroot/x/usr/include -Is/y"
        );
    }

    #[test]
    fn mig_and_byacc_outputs_are_compiled() {
        let dir = std::env::temp_dir().join(format!("forge-ninja-gen-{}", std::process::id()));
        fs::create_dir_all(dir.join("src")).unwrap();
        for file in ["src/main.c", "src/notify.defs", "src/parse.y"] {
            fs::write(dir.join(file), "\n").unwrap();
        }
        let mut m = manifest(DYLIB);
        m.dir = dir.clone();
        m.sources = vec![String::from("src/*")];
        // By default only the client side, as Xcode's MIG rule.
        let client = build_ninja(&[m.clone()], "arm64-graphyx");
        for line in [
            "build libhello/gen/notifyUser.c | libhello/gen/notify.h: mig ",
            "  sheader = /dev/null\n  user = libhello/gen/notifyUser.c\n  server = /dev/null\n  migflags = \n",
        ] {
            assert!(client.contains(line), "missing {line:?} in {client}");
        }
        assert!(!client.contains("notifyServer"), "{client}");
        m.mig_server = vec![String::from("src/notify.defs")];
        m.mig_flags = vec![String::from("-novouchers")];
        let ninja = build_ninja(&[m.clone()], "arm64-graphyx");
        for line in [
            "build libhello/gen/notifyUser.c libhello/gen/notifyServer.c | libhello/gen/notify.h libhello/gen/notifyServer.h: mig ",
            "command = mig -arch arm64 $migflags $includes -header $header -sheader $sheader",
            "  sheader = libhello/gen/notifyServer.h\n  user = libhello/gen/notifyUser.c\n  server = libhello/gen/notifyServer.c\n  migflags = -novouchers\n",
            "build libhello/gen/notifyServer.c.o: cc libhello/gen/notifyServer.c || libhello/gen/notify.h libhello/gen/parse.h",
            "build libhello/gen/parse.c | libhello/gen/parse.h: byacc ",
            "build libhello/src_main.c.o: cc ",
            " -Ilibhello/gen\n",
        ] {
            assert!(ninja.contains(line), "missing {line:?} in {ninja}");
        }
        m.mig_server = vec![String::from("src/other.defs")];
        let manifests = BTreeMap::from([(m.name.clone(), m.clone())]);
        let err = emit(
            Path::new("/"),
            &manifests,
            &[m.name.clone()],
            flags::target("arm64-graphyx").expect("a table target"),
            &BTreeMap::new(),
            "llvm-ar",
        )
        .err()
        .expect("an unmatched mig_server is an error");
        assert!(
            err.contains("mig_server src/other.defs matches no .defs source"),
            "{err}"
        );
        fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn iig_and_swift_wait_for_their_subsystems() {
        for (file, stage) in [
            ("src/Driver.iig", "E-NOT-BUILT S10"),
            ("src/App.swift", "E-NOT-BUILT S02"),
        ] {
            let dir =
                std::env::temp_dir().join(format!("forge-ninja-nb-{}-{stage}", std::process::id()));
            fs::create_dir_all(dir.join("src")).unwrap();
            fs::write(dir.join(file), "\n").unwrap();
            let mut m = manifest(DYLIB);
            m.dir = dir.clone();
            m.sources = vec![String::from("src/*")];
            let mut manifests = BTreeMap::new();
            manifests.insert(m.name.clone(), m);
            let target = flags::target("x86_64-graphyx").unwrap();
            let err = emit(
                Path::new("/"),
                &manifests,
                &[String::from("libhello")],
                target,
                &BTreeMap::new(),
                "llvm-ar",
            )
            .err()
            .expect("not built");
            assert!(err.contains(stage), "{err}");
            fs::remove_dir_all(&dir).ok();
        }
    }

    /// A tree declared `incomplete` that names no source is carried, not built:
    /// it makes no claim to link, so the build stays green. The moment it says
    /// it works, or names a source that produces nothing, the refusal is back.
    #[test]
    fn a_declared_but_unbuilt_tree_makes_no_claim_to_link() {
        let dir = std::env::temp_dir().join(format!("forge-ninja-declared-{}", std::process::id()));
        fs::create_dir_all(dir.join("src")).unwrap();
        fs::write(dir.join("src/api.h"), "\n").unwrap();
        for (state, accepted) in [("incomplete", true), ("working", false)] {
            let text = DYLIB
                .replace("state = \"working\"", &format!("state = \"{state}\""))
                .replace("sources = [\"src/*.c\"]", "sources = []");
            let mut m = manifest(&text);
            m.dir = dir.clone();
            let manifests = BTreeMap::from([(m.name.clone(), m)]);
            let answer = emit_ok(&manifests, &["libhello"]);
            match (accepted, answer) {
                (true, Ok(_)) => {}
                (true, Err(err)) => panic!("an incomplete tree with no sources must build: {err}"),
                (false, Ok(_)) => panic!("a working component that links nothing must be refused"),
                (false, Err(err)) => assert!(
                    err.contains("sources compile to none"),
                    "the refusal must still name the reason: {err}"
                ),
            }
        }
        fs::remove_dir_all(&dir).ok();
    }

    /// A component whose link would have nothing to link fails the build
    /// instead of leaving no artifact behind a green build.
    #[test]
    fn libsystem_stages_the_compatibility_symlinks_and_framework_links() {
        let text = "name = \"libSystem\"\nlayer = \"foundation\"\nlicense = \"APSL-2.0\"\n\
                    state = \"working\"\nkind = \"dylib\"\nsources = [\"src/*.c\"]\n\
                    install_name = \"/usr/lib/libSystem.B.dylib\"\n\
                    [exports]\nlibs = [\"libSystem.B.dylib\"]\n";
        let ninja = build_ninja(&[manifest(text)], "x86_64-graphyx");
        for want in [
            "build sysroot/libSystem/usr/lib/libSystem.dylib: symlink | sysroot/libSystem/usr/lib/libSystem.B.dylib",
            "link = libSystem.B.dylib",
            "build sysroot/libSystem/usr/lib/libc.dylib: symlink | sysroot/libSystem/usr/lib/libSystem.B.dylib",
            "link = libSystem.dylib",
            "build sysroot/libSystem/System/Library/Frameworks/System.framework/Versions/Current: symlink",
            "link = B",
            "build sysroot/libSystem/System/Library/Frameworks/System.framework/Versions/B/System: symlink",
            "link = ../../../../../../usr/lib/libSystem.B.dylib",
        ] {
            assert!(ninja.contains(want), "missing {want:?} in:\n{ninja}");
        }
        let plain = build_ninja(&[manifest(DYLIB)], "x86_64-graphyx");
        assert!(!plain.contains("link = libSystem.dylib"), "{plain}");
    }

    #[test]
    fn a_link_with_nothing_to_link_is_refused() {
        let dir = std::env::temp_dir().join(format!("forge-ninja-empty-{}", std::process::id()));
        fs::create_dir_all(dir.join("src")).unwrap();
        for file in ["src/api.h", "src/notes.txt"] {
            fs::write(dir.join(file), "\n").unwrap();
        }
        for (kind, sources, refusal) in [
            ("executable", "src/*.h", "sources compile to none"),
            ("static-lib", "src/*.h", "sources compile to none"),
            (
                "dylib",
                "src/*",
                "src/notes.txt has an extension no rule builds",
            ),
            ("dylib", "src/main.c", "source 'src/main.c' names no file"),
        ] {
            let mut m = manifest(DYLIB);
            m.dir = dir.clone();
            m.kind = String::from(kind);
            m.sources = vec![String::from(sources)];
            let manifests = BTreeMap::from([(m.name.clone(), m)]);
            let err = emit_err(&manifests, &["libhello"]);
            assert!(
                err.contains("E-SCHEMA") && err.contains(refusal),
                "{kind} {sources}: {err}"
            );
        }
        fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn source_files_pick_the_clang_dialect() {
        let dir = std::env::temp_dir().join(format!("forge-ninja-{}", std::process::id()));
        let _ = fs::create_dir_all(dir.join("src"));
        for (file, body) in [
            ("src/main.c", "int main(void){return 0;}\n"),
            ("src/view.m", "int view;\n"),
            ("src/glue.mm", "int glue;\n"),
            ("src/entry.S", "nop\n"),
        ] {
            fs::write(dir.join(file), body).unwrap();
        }
        let mut m = crate::manifest::parse(
            "name = \"hello\"\nlayer = \"apps\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\n\
             kind = \"executable\"\nsources = [\"src/*\"]\n",
        )
        .unwrap();
        m.dir = dir.clone();
        let ninja = build_ninja(&[m], "x86_64-graphyx");
        for rule in [
            "src_main.c.o: cc",
            "src_view.m.o: objc",
            "src_glue.mm.o: objcxx",
            "src_entry.S.o: as",
        ] {
            assert!(ninja.contains(rule), "missing {rule} in {ninja}");
        }
        fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn apple_versions_reexports_and_umbrella_reach_the_linker() {
        let core = manifest(&DYLIB.replace("libhello", "libcore"));
        let m = manifest(&DYLIB.replace(
            "[exports]",
            "current_version = \"1.2.3\"\ncompatibility_version = \"1.0.0\"\n\
             umbrella = \"System\"\nreexports = [\"libcore\"]\n\
             [deps]\ninternal = [\"libcore\"]\n[exports]",
        ));
        let ninja = build_ninja(&[core, m], "x86_64-graphyx");
        for flag in [
            "-current_version 1.2.3",
            "-compatibility_version 1.0.0",
            "-umbrella System",
            "-reexport_library sysroot/libcore/usr/lib/libcore.dylib",
        ] {
            assert!(ninja.contains(flag), "missing {flag} in {ninja}");
        }
        assert!(ninja.contains("link_flags = "), "{ninja}");
    }

    /// The list is an input of the link, reached from the build directory, so
    /// editing it relinks the dylib.
    #[test]
    fn an_unexported_symbols_list_is_a_link_flag_and_a_link_input() {
        let m = manifest(&DYLIB.replace(
            "[exports]",
            "unexported_symbols = [\"Libraries/libhello/unexports\"]\n[exports]",
        ));
        let ninja = build_ninja(&[m], "x86_64-graphyx");
        let list = from_build(Path::new("Libraries/libhello/unexports"));
        assert!(
            ninja.contains(&format!("-unexported_symbols_list {list}")),
            "{ninja}"
        );
        let link = ninja
            .lines()
            .find(|l| l.contains(": link_dylib "))
            .expect("a dylib link edge");
        assert!(link.ends_with(&format!(" | {list}")), "{link}");
    }

    /// Apple's own lists give the layout and the second names, and only Apple's
    /// linker reads an alias list.
    #[test]
    fn order_and_alias_lists_are_link_flags_and_link_inputs() {
        let ninja = |key: &str| {
            build_ninja(
                &[manifest(&DYLIB.replace(
                    "[exports]",
                    &format!("{key} = [\"Libraries/libhello/list\"]\n[exports]"),
                ))],
                "x86_64-graphyx",
            )
        };
        let list = from_build(Path::new("Libraries/libhello/list"));
        for (key, flag, rule) in [
            ("order_files", "-order_file", ": link_dylib "),
            ("alias_lists", "-alias_list", ": link_dylib_ld64 "),
        ] {
            let text = ninja(key);
            assert!(text.contains(&format!("{flag} {list}")), "{text}");
            let link = text
                .lines()
                .find(|l| l.contains(rule))
                .expect("a dylib link edge");
            assert!(link.ends_with(&format!(" | {list}")), "{link}");
        }
    }

    /// libc++abi's exports are split over several lists; each one is passed and
    /// each one relinks the dylib.
    #[test]
    fn every_exported_symbols_list_is_a_link_flag_and_a_link_input() {
        let m = manifest(&DYLIB.replace(
            "[exports]",
            "exported_symbols = [\"Libraries/libhello/a.exp\", \"Libraries/libhello/b.exp\"]\n[exports]",
        ));
        let ninja = build_ninja(&[m], "arm64-graphyx");
        let link = ninja
            .lines()
            .find(|l| l.contains(": link_dylib "))
            .expect("a dylib link edge");
        let mut inputs = String::from(" |");
        for list in ["Libraries/libhello/a.exp", "Libraries/libhello/b.exp"] {
            let list = from_build(Path::new(list));
            assert!(
                ninja.contains(&format!("-exported_symbols_list {list}")),
                "{ninja}"
            );
            inputs.push_str(&format!(" {list}"));
        }
        assert!(link.ends_with(&inputs), "{link}");
    }

    #[test]
    fn upward_dependencies_link_as_upward_libraries() {
        let child = manifest(&DYLIB.replace("libhello", "libsystem_pthread"));
        let mut parent = manifest(&DYLIB.replace("libhello", "libsystem_c"));
        parent.deps.upward = vec![String::from("libsystem_pthread")];
        let ninja = build_ninja(&[child, parent], "arm64-graphyx");
        assert!(
            ninja.contains(
                "-upward_library sysroot/libsystem_pthread/usr/lib/libsystem_pthread.dylib"
            ),
            "{ninja}"
        );
    }

    /// `-upward_library` and `-reexport_library` take a path; a producer that
    /// exports a `.tbd` is linked by name with ld64's `-upward-l<name>` and
    /// `-reexport-l<name>` instead.
    #[test]
    fn a_stub_producer_is_linked_upward_or_reexported_by_name() {
        let mut child = manifest(&DYLIB.replace("libhello", "libsystem_pthread"));
        child.exports.libs = vec![String::from("libsystem_pthread.tbd")];
        let mut parent = manifest(&DYLIB.replace("libhello", "libsystem_c"));
        parent.deps.upward = vec![child.name.clone()];
        let mut umbrella = manifest(&DYLIB.replace("libhello", "libSystem"));
        umbrella.deps.internal = vec![child.name.clone()];
        umbrella.reexports = vec![child.name.clone()];
        let manifests = BTreeMap::from([(child.name.clone(), child)]);
        assert_eq!(
            link_flags(&parent, &manifests),
            vec!["-upward-lsystem_pthread"]
        );
        assert_eq!(
            link_flags(&umbrella, &manifests),
            vec!["-reexport-lsystem_pthread"]
        );
    }

    /// A partial build orders neither an upward library nor what it depends on.
    /// A link may name only the aliases this build makes: the upward library's
    /// and those of the members it re-exports, not its private dependencies'.
    #[test]
    fn a_partial_build_makes_every_reexport_alias_it_links() {
        let dylib = |name: &str| {
            let mut m = manifest(&DYLIB.replace("libhello", name));
            m.install_name = format!("/usr/lib/system/{name}.dylib");
            m.stub = format!("{name}.tbd");
            m
        };
        let mut umbrella = dylib("libumbrella");
        umbrella.deps.internal = vec![String::from("libmember"), String::from("libprivate")];
        umbrella.reexports = vec![String::from("libmember")];
        let mut client = dylib("libclient");
        client.deps.upward = vec![String::from("libumbrella")];
        let manifests: BTreeMap<String, Manifest> =
            [umbrella, dylib("libmember"), dylib("libprivate"), client]
                .into_iter()
                .map(|m| (m.name.clone(), m))
                .collect();
        let ninja = emit_for(&manifests, &[String::from("libclient")], "x86_64-graphyx");
        for (name, wanted) in [
            ("libumbrella", true),
            ("libmember", true),
            ("libprivate", false),
        ] {
            let alias = format!("sysroot/reexports/{name}.dylib");
            assert_eq!(
                ninja.contains(&format!("build {alias}: symlink")),
                wanted,
                "{ninja}"
            );
            assert_eq!(ninja.matches(&alias).count() > 0, wanted, "{ninja}");
        }
    }

    /// The umbrella of a program links a framework that is inside another one.
    #[test]
    fn a_reexported_framework_has_an_alias_where_lld_looks_for_it() {
        let framework = |name: &str, dir: &str| {
            let mut m = manifest(&DYLIB.replace("libhello", name));
            m.kind = String::from("framework");
            m.framework_version = String::from("A");
            m.install_name = format!("{dir}/{name}.framework/Versions/A/{name}");
            m
        };
        let outer = "/System/Library/Frameworks/Outer.framework/Versions/A/Frameworks";
        let mut umbrella = framework("Outer", "/System/Library/Frameworks");
        umbrella.deps.internal = vec![String::from("Inner")];
        umbrella.reexports = vec![String::from("Inner")];
        let mut client = manifest(&DYLIB.replace("libhello", "libclient"));
        client.deps.internal = vec![String::from("Outer")];
        let manifests: BTreeMap<String, Manifest> = [umbrella, framework("Inner", outer), client]
            .into_iter()
            .map(|m| (m.name.clone(), m))
            .collect();
        let order = ["Inner", "Outer", "libclient"].map(String::from);
        let ninja = emit_for(&manifests, &order, "x86_64-graphyx");
        let alias = "sysroot/reexports/Inner.framework/Versions/A/Inner";
        assert!(
            ninja.contains(&format!("build {alias}: symlink\n")),
            "{ninja}"
        );
        assert!(
            ninja.contains("link = ../../../../Inner/System/Library/Frameworks/Outer.framework/"),
            "{ninja}"
        );
        let edge = ninja
            .split("\nbuild ")
            .find(|edge| edge.starts_with("libclient/libclient.dylib:"))
            .unwrap();
        assert!(edge.contains(alias), "{edge}");
        assert!(edge.contains("-F sysroot/reexports"), "{edge}");
    }

    /// S01 and 2.6: an upward link goes against the producer's `.tbd`, so the
    /// producer's dylib is no input of the link that names it upward. Were it
    /// one, every real pair (libup links liblo, liblo links libup upward)
    /// would be a dependency cycle ninja refuses to build.
    #[test]
    fn an_upward_pair_is_no_dependency_cycle() {
        if !ninja_available() {
            eprintln!("skipped: ninja is not on this host");
            return;
        }
        let mut lo = manifest(&DYLIB.replace("libhello", "liblo"));
        lo.deps.upward = vec![String::from("libup")];
        let mut up = manifest(&DYLIB.replace("libhello", "libup"));
        up.deps.internal = vec![String::from("liblo")];
        let ninja = build_ninja(&[lo, up], "x86_64-graphyx");
        let dir = std::env::temp_dir().join(format!("forge-ninja-upward-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("build.ninja"), &ninja).unwrap();
        let out = std::process::Command::new("ninja")
            .arg("-C")
            .arg(&dir)
            .args(["-n", "libup/libup.dylib"])
            .output()
            .expect("ninja runs");
        fs::remove_dir_all(&dir).ok();
        let said = String::from_utf8_lossy(&out.stderr);
        assert!(out.status.success(), "ninja -n: {said}\n{ninja}");
    }

    /// Without `exports.libs` a dylib is `lib<name>.dylib`, or `<name>.dylib`
    /// when the name already starts with `lib`, and a dependent links that
    /// same file as staged in the sysroot.
    #[test]
    fn a_dylib_without_exports_libs_is_linked_by_the_name_it_gets() {
        let x86 = flags::target("x86_64-graphyx").unwrap();
        for (name, file) in [("libbase", "libbase.dylib"), ("base", "libbase.dylib")] {
            let mut m = manifest(&DYLIB.replace("libhello", name));
            m.exports.libs.clear();
            let path = format!("{name}/{file}");
            assert_eq!(output_path(&m, x86).as_deref(), Some(path.as_str()));
            assert_eq!(link_input(&m), format!("sysroot/{name}/usr/lib/{file}"));
        }
    }

    /// `forge sdk` stages whatever this returns, so the name here is the one that
    /// lands in the sysroot: `libhello/libhello.dylib`, never `liblibhello`.
    #[test]
    fn output_path_names_the_artifact_the_linker_writes() {
        let m = manifest(DYLIB);
        let x86 = flags::target("x86_64-graphyx").unwrap();
        assert_eq!(
            output_path(&m, x86).as_deref(),
            Some("libhello/libhello.dylib")
        );
        let mut exe = manifest(DYLIB);
        exe.kind = String::from("executable");
        assert_eq!(output_path(&exe, x86).as_deref(), Some("libhello/libhello"));
    }

    /// Known-gap symbols are the only ones the linker may leave undefined:
    /// each symbol listed for this component and target becomes `-U <symbol>`,
    /// and a gap listed for another target does not reach this link.
    #[test]
    fn known_gap_symbols_become_a_per_symbol_undefined_allowance() {
        let tree = std::env::temp_dir().join(format!("forge-ninja-gaps-{}", std::process::id()));
        fs::create_dir_all(tree.join("Manifests")).unwrap();
        fs::write(
            tree.join("Manifests/known-gaps.toml"),
            "[[gap]]\ncomponent = \"libhello\"\ntarget = \"x86_64-graphyx\"\n\
             provider = \"Libc\"\nsymbols = [\"_printf\", \"_abort\"]\n",
        )
        .unwrap();
        let manifests = BTreeMap::from([(String::from("libhello"), manifest(DYLIB))]);
        let run = |target: &str| {
            emit(
                &tree,
                &manifests,
                &[String::from("libhello")],
                flags::target(target).unwrap(),
                &BTreeMap::new(),
                "llvm-ar",
            )
            .expect("emits")
            .text
        };
        let x86 = run("x86_64-graphyx");
        let arm = run("arm64-graphyx");
        fs::remove_dir_all(&tree).ok();
        assert!(x86.contains("-U _abort -U _printf"), "{x86}");
        assert!(!x86.contains("dynamic_lookup"), "{x86}");
        assert!(!arm.contains("-U _abort"), "{arm}");
    }

    #[test]
    fn a_variant_compiles_the_matching_source_again_with_its_flags() {
        let text = with(
            DYLIB,
            "kind = \"dylib\"\n[[variant]]\nname = \"EXTRA\"\nfiles = [\"main.c\"]\n\
             cflags = [\"-DEXTRA=1\", \"-DOTHER=2\"]\n",
        );
        let ninja = build_ninja(&[manifest(&text)], "x86_64-graphyx");
        assert!(
            ninja.contains("build libhello/variants/EXTRA/src_main.c.o: cc "),
            "{ninja}"
        );
        assert!(
            ninja.contains("  cflags = -DEXTRA=1 -DOTHER=2\n"),
            "{ninja}"
        );
        assert!(
            ninja.contains("libhello/variants/EXTRA/src_main.c.o"),
            "{ninja}"
        );
    }

    #[test]
    fn a_target_scoped_variant_is_skipped_on_other_targets() {
        let text = with(
            DYLIB,
            "kind = \"dylib\"\n[[variant]]\nname = \"X86ONLY\"\nfiles = [\"main.c\"]\n\
             targets = [\"x86_64-graphyx\"]\ncflags = [\"-DX86=1\"]\n",
        );
        let x86 = build_ninja(&[manifest(&text)], "x86_64-graphyx");
        let arm = build_ninja(&[manifest(&text)], "arm64-graphyx");
        assert!(
            x86.contains("libhello/variants/X86ONLY/src_main.c.o"),
            "{x86}"
        );
        assert!(!arm.contains("libhello/variants/X86ONLY"), "{arm}");
    }
}
