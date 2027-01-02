// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
mod audit;
mod availability;
mod bootstrap;
mod census;
mod census_read;
mod codesign;
mod ctype;
mod entitlements;
mod error_strings;
mod flags;
mod graph;
mod host;
mod hostinfo;
mod icu;
mod image;
mod install;
mod libc_features;
mod license;
mod links;
mod locale;
mod macho;
mod manifest;
mod ninja;
mod parity;
mod patch;
mod recipe;
mod scan;
mod sdkfw;
mod syscalls;
mod system_version;
mod testrun;
mod tic;
mod vendors;
mod xcode;
mod xcrun;

use std::collections::BTreeMap;
use std::process::exit;

#[derive(Clone, Copy, PartialEq)]
enum Cmd {
    Build,
    Flags,
    Bootstrap,
    Graph,
    Shell,
    Audit,
    AuditSize,
    Sdk,
    HostInfo,
    Test,
    CheckLinks,
    Image,
    Codesign,
    Symbolicate,
    Recipe,
}

/// One text for `forge help` and a usage error, so the two cannot drift.
const USAGE: &str = "usage: forge [--root <tree>] <command>
usage: forge build [-t <target>] [--ninja-only] [<component>|<layer>|sdk...]
usage: forge flags [-t <target>] <component>...
usage: forge flags --codegen <word>...
usage: forge bootstrap [--verify] [--refetch] [-j <jobs>] [buildtools|llvm...]
usage: forge graph [--reverse] [--forbid] [<component>...]
usage: forge shell [-t <target>] [--print] [<component>]
usage: forge sdk [-t <target>]
usage: forge hostinfo [-productName|-productVersion|-buildVersion]
usage: forge parity --framework <name>|all [--check]
usage: forge test [<name>...]
usage: forge check-links [-t <target>] [<component>...]
usage: forge image [-t <target>] [--add <directory>] <name>
usage: forge vendors check | import <name> --tag <tag>
usage: forge audit [license|size] [-t <target>]
usage: forge codesign [--verify | --cdhash] [--identifier <id>] [--entitlements <file>] [--runtime] [--library-validation] <mach-o>...
usage: forge census [--sysroot <dir>] [--map <prefix>=<dir>]... [--imports all|missing] [--json] <mach-o>...
usage: forge symbolicate   (not built yet: exit 3, E-NOT-BUILT)
usage: forge xcode survey <project.pbxproj> <target> [--platform <name>] [--arch <name>]
usage: forge stage <from> <to>   (internal: run by ninja's stage edges)
usage: forge recipe [-t <target>] <component>   (internal: run by the ninja edge of an upstream component)
usage: forge interface <dylib> <out.tbd>   (internal: run by ninja's interface edges)
usage: forge tic <out> <terminfo.src>   (internal: run by ncurses' generate edges)
usage: forge ctype <out> <UnicodeData.txt> <EastAsianWidth.txt> <emoji-data.txt>   (internal: run by Libc's generate edge)
usage: forge locale <out dir> <UnicodeData.txt> <EastAsianWidth.txt> <emoji-data.txt>   (internal: the same)
usage: forge icu-data <out.dat> <icu4c/source>   (internal: run by ICU's ninja edge)";

fn help() -> ! {
    println!("forge — the GRAPHYX build tool\n\n{USAGE}");
    exit(0);
}

fn usage() -> ! {
    eprintln!("{USAGE}");
    exit(2);
}

/// A command whose tool is not written yet (S01): the exit status tells CI and
/// scripts "not built here" apart from "failed here".
fn not_built(stage: &str, what: &str) -> Result<(), String> {
    Err(format!(
        "error: E-NOT-BUILT {stage}: {what} is not built yet"
    ))
}

/// The tree is the nearest ancestor holding the manifest graph, or failing that
/// its own `build/`. makedefs runs its host tools from inside
/// `build/<target>/xnu/src`, where `current_dir` is a build directory, not the
/// tree; a fixture tree has a `build/` but no manifests, and must not be
/// widened to the checkout that contains it.
fn tree_root(from: std::path::PathBuf) -> std::path::PathBuf {
    // `Tests/` holds `Tests/apps/hello-cli`, and `apps` is a layer, so a
    // component-holding directory is only an anchor when the path came from a
    // build tree; anywhere else it is a directory that looks like a tree.
    let under_build = passes_through_build(&from);
    for dir in from.ancestors() {
        if dir.join("Manifests/xnu/manifest.toml").is_file() {
            return dir.to_path_buf();
        }
        // A fixture tree carries its components before it has a `build/`;
        // without this it is widened to the checkout that contains it.
        if under_build && holds_components(dir) {
            return dir.to_path_buf();
        }
        // A tree whose manifests are not there yet, or a fixture tree: its own
        // `build/` is the anchor. Nearest wins, so a fixture is never widened
        // to the checkout that happens to contain it.
        if dir.join("build").is_dir() {
            return dir.to_path_buf();
        }
    }
    from
}

/// True when `from` sits below a `build/` before it reaches the checkout that
/// holds it: the shape every fixture tree under `forge-tests/` has.
fn passes_through_build(from: &std::path::Path) -> bool {
    for dir in from.ancestors().skip(1) {
        if dir.join("Manifests/xnu/manifest.toml").is_file() {
            return false;
        }
        if dir.file_name().is_some_and(|name| name == "build") {
            return true;
        }
    }
    false
}

/// True when `dir` is itself a tree: a layer directory holding a component's
/// manifest, in the `<layer>/<component>/manifest.toml` shape discovery reads.
fn holds_components(dir: &std::path::Path) -> bool {
    let Ok(entries) = std::fs::read_dir(dir) else {
        return false;
    };
    entries.flatten().any(|layer| {
        let layer = layer.path();
        graph::is_layer(&layer.file_name().unwrap_or_default().to_string_lossy())
            && std::fs::read_dir(&layer).is_ok_and(|components| {
                components
                    .flatten()
                    .any(|c| c.path().join("manifest.toml").is_file())
            })
    })
}

/// Where outputs go: `BUILD_DIR` when it is set (a relative value is taken
/// from the tree), else `<tree>/build`. A per-run directory is what
/// AGENTS.md asks for, and this variable is how a run names one.
fn build_root(tree: &std::path::Path) -> std::path::PathBuf {
    match std::env::var("BUILD_DIR") {
        Ok(dir) if !dir.trim().is_empty() => {
            let dir = std::path::PathBuf::from(dir);
            if dir.is_absolute() {
                dir
            } else {
                tree.join(dir)
            }
        }
        _ => tree.join("build"),
    }
}

/// A binary installed under another name answers as that tool: `forge` linked to
/// `xcrun` is the front end Apple's makefiles call, not a wrapper around one.
fn invoked_as(argv0: &std::path::Path, name: &str) -> bool {
    argv0
        .file_name()
        .map(|n| n.to_string_lossy() == name)
        .unwrap_or(false)
}

fn main() {
    let argv0 = std::env::args_os()
        .next()
        .map(std::path::PathBuf::from)
        .unwrap_or_default();
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    let argv = args.clone();
    let mut root: Option<std::path::PathBuf> = None;
    while args.first().map(String::as_str) == Some("--root") {
        args.remove(0);
        let Some(dir) = (!args.is_empty()).then(|| args.remove(0)) else {
            usage();
        };
        root = Some(std::path::PathBuf::from(dir));
    }
    let Some(cmd_arg) = (!args.is_empty()).then(|| args.remove(0)) else {
        usage();
    };
    if cmd_arg == "help" || cmd_arg == "--help" || args.iter().any(|a| a == "--help" || a == "-h") {
        help();
    }
    if cmd_arg == "--version" {
        println!("forge {}", env!("CARGO_PKG_VERSION"));
        return;
    }

    let tree = match root {
        Some(dir) => dir,
        None => tree_root(std::env::current_dir().expect("forge must run from the tree root")),
    };

    // Parity reads its own flags, our headers and the index; it needs the tree
    // for `Frameworks/` and `Docs/spec/parity`, not the manifest graph.
    if cmd_arg == "parity" {
        report(parity::run(&tree, &args));
        return;
    }

    // `MakeInc.cmd:106,111` assigns `XCRUN = /usr/bin/xcrun` with no PATH
    // lookup, so the front end answers under that name too: the binary is the
    // implementation, and Apple's makefiles reach it without a shell in between
    // (SYSTEM-DESIGN.md:6070).
    if invoked_as(&argv0, "xcrun") {
        report(xcrun::sdk_front_end(&tree, "x86_64-graphyx", &argv));
        return;
    }

    // ninja's `stage` edges run this (S01): copy only when the bytes differ,
    // so restat sees an unchanged file as unchanged.
    if cmd_arg == "stage" {
        match args.as_slice() {
            [from, to] => report(stage(std::path::Path::new(from), std::path::Path::new(to))),
            _ => usage(),
        }
        return;
    }

    // ninja's `stub` edges run this: a hand-written TBD contract becomes the
    // Mach-O stub dylib Apple's ld64 reads without TAPI support
    // (Tools/forge/src/macho.rs, ADR-133).
    if cmd_arg == "stub" {
        match args.as_slice() {
            [arch, from, to] => report(stub_lib(arch, from, std::path::Path::new(to))),
            _ => usage(),
        }
        return;
    }

    // ninja's `interface` edges run this: the text stub of a built dylib, for the SDK
    // of a recipe (Tools/forge/src/recipe.rs, ADR-565).
    if cmd_arg == "interface" {
        match args.as_slice() {
            [from, to] => report(recipe::write_interface(
                std::path::Path::new(from),
                std::path::Path::new(to),
                stage,
            )),
            _ => usage(),
        }
        return;
    }

    // ninja's `strip` edges run this: a header without the blocks its install
    // list's `strip` line names (Tools/forge/src/install.rs).
    if cmd_arg == "strip" {
        match args.as_slice() {
            [begin, end, from, to] => report(
                std::fs::read(from)
                    .map_err(|e| e.to_string())
                    .and_then(|bytes| install::strip(&bytes, begin, end))
                    .and_then(|bytes| std::fs::write(to, bytes).map_err(|e| e.to_string()))
                    .map_err(|e| format!("error: strip {from}: {e}")),
            ),
            _ => usage(),
        }
        return;
    }

    // A `generate` step with `tool = "forge"` runs this: the user side of xnu's
    // syscalls.master (Tools/forge/src/syscalls.rs).
    if cmd_arg == "syscalls" {
        report(syscalls::run(&args));
        return;
    }

    // And Libc's libc-features.h from its platform Makefile
    // (Tools/forge/src/libc_features.rs).
    if cmd_arg == "libc-features" {
        report(libc_features::run(&args));
        return;
    }

    // ninja's `generate` edges of ncurses run this: the terminfo database the
    // image ships at /usr/share/terminfo, from the tree's own terminfo.src
    // (Tools/forge/src/tic.rs, ADR-190).
    if cmd_arg == "tic" {
        match args.as_slice() {
            [out, src] => report(tic::run(out, src)),
            _ => usage(),
        }
        return;
    }

    // And Libc's LC_CTYPE from the vendored Unicode data
    // (Tools/forge/src/ctype.rs, ADR-193).
    if cmd_arg == "ctype" {
        match args.as_slice() {
            [out, ud, eaw, emoji] => report(ctype::run(out, ud, eaw, emoji)),
            _ => usage(),
        }
        return;
    }

    // And the six categories of en_US.UTF-8 (Tools/forge/src/locale.rs, ADR-195).
    if cmd_arg == "locale" {
        match args.as_slice() {
            [out, ud, eaw, emoji] => report(locale::run(out, ud, eaw, emoji)),
            _ => usage(),
        }
        return;
    }

    // And the data file of libicucore (Tools/forge/src/icu.rs, ADR-197).
    if cmd_arg == "icu-data" {
        match args.as_slice() {
            [out, source] => report(icu::run(out, source)),
            _ => usage(),
        }
        return;
    }

    // And SystemVersion.plist of the images (Tools/forge/src/system_version.rs, ADR-841).
    if cmd_arg == "system-version" {
        match args.as_slice() {
            [out] => report(system_version::run(out)),
            _ => usage(),
        }
        return;
    }

    // And the texts of Security.framework's errors, from the comments of its
    // headers (Tools/forge/src/error_strings.rs).
    if cmd_arg == "error-strings" {
        report(error_strings::run(&args));
        return;
    }

    // Apple's Xcode project and xcconfig files, read for the source survey
    // (Tools/forge/src/xcode.rs).
    if cmd_arg == "xcode" {
        report(xcode::run(&args));
        return;
    }

    // And this: a header of AvailabilityVersions from its template and the
    // release table (Tools/forge/src/availability.rs).
    if cmd_arg == "availability" {
        report(availability::run(&args));
        return;
    }

    // What Mach-O programs built elsewhere need, against what this tree
    // provides (Tools/forge/src/census.rs, ADR-1090).
    if cmd_arg == "census" {
        report(census::run(&tree, &args));
        return;
    }

    // The code-generation words of a command line somebody else wrote
    // (ADR-762): the same filter `forge flags` puts forge's own through.
    if cmd_arg == "flags" && args.first().is_some_and(|a| a == "--codegen") {
        println!(
            "{}",
            flags::codegen(args[1..].iter().map(String::as_str)).join(" ")
        );
        return;
    }

    if cmd_arg == "vendors" {
        match args.first().map(String::as_str) {
            None | Some("check") => report(vendors::check(&tree)),
            Some("import") => match &args[1..] {
                [name, flag, tag] if flag == "--tag" => report(vendors::import(&tree, name, tag)),
                _ => usage(),
            },
            _ => usage(),
        }
        return;
    }

    let mut target = String::from("x86_64-graphyx");
    let mut names: Vec<String> = Vec::new();
    let mut reverse = false;
    let mut forbid = false;
    let mut print_only = false;
    let mut ninja_only = false;

    let cmd = match cmd_arg.as_str() {
        "build" => {
            let mut rest = args.iter();
            while let Some(arg) = rest.next() {
                match arg.as_str() {
                    "-t" => target = rest.next().cloned().unwrap_or_else(|| usage()),
                    "--ninja-only" => ninja_only = true,
                    other if other.starts_with('-') => usage(),
                    other => names.push(other.to_string()),
                }
            }
            Cmd::Build
        }
        "flags" => {
            let mut rest = args.iter();
            while let Some(arg) = rest.next() {
                match arg.as_str() {
                    "-t" => target = rest.next().cloned().unwrap_or_else(|| usage()),
                    other if other.starts_with('-') => usage(),
                    other => names.push(other.to_string()),
                }
            }
            if names.is_empty() {
                usage();
            }
            Cmd::Flags
        }
        "graph" => {
            for arg in &args {
                match arg.as_str() {
                    "--reverse" => reverse = true,
                    "--forbid" => forbid = true,
                    other if other.starts_with('-') => usage(),
                    other => names.push(other.to_string()),
                }
            }
            Cmd::Graph
        }
        "bootstrap" => {
            if !bootstrap::args_valid(&args) {
                usage();
            }
            Cmd::Bootstrap
        }
        "sdk" => {
            // `forge sdk` with nothing else merges the tree; with a query or a
            // tool name it is the xcrun-like front end (S03).
            let mut rest = args.iter();
            while let Some(arg) = rest.next() {
                if arg == "-t" {
                    target = rest.next().cloned().unwrap_or_else(|| usage());
                } else {
                    names.push(arg.clone());
                }
            }
            Cmd::Sdk
        }
        "hostinfo" => {
            // `forge hostinfo` is the sw_vers front end; every argument is a
            // query, so nothing here consumes forge's own -t.
            names = args.clone();
            Cmd::HostInfo
        }
        "shell" => {
            let mut rest = args.iter();
            while let Some(arg) = rest.next() {
                match arg.as_str() {
                    "--print" => print_only = true,
                    "-t" => target = rest.next().cloned().unwrap_or_else(|| usage()),
                    other if other.starts_with('-') => usage(),
                    other => names.push(other.to_string()),
                }
            }
            Cmd::Shell
        }
        "audit" => {
            if let Some(t) = args.iter().position(|a| a == "-t") {
                target = args.get(t + 1).cloned().unwrap_or_else(|| usage());
            }
            match args.first().map(String::as_str) {
                None | Some("license") => Cmd::Audit,
                Some("size") => Cmd::AuditSize,
                _ => usage(),
            }
        }
        "test" => {
            names = args.clone();
            Cmd::Test
        }
        "check-links" => {
            let mut rest = args.iter();
            while let Some(arg) = rest.next() {
                match arg.as_str() {
                    "-t" => target = rest.next().cloned().unwrap_or_else(|| usage()),
                    other if other.starts_with('-') => usage(),
                    other => names.push(other.to_string()),
                }
            }
            Cmd::CheckLinks
        }
        "image" => {
            let mut rest = args.iter().peekable();
            while let Some(arg) = rest.peek() {
                if arg.as_str() == "-t" {
                    rest.next();
                    target = rest.next().cloned().unwrap_or_else(|| usage());
                } else {
                    break;
                }
            }
            names = rest.cloned().collect();
            let add = names.first().is_some_and(|name| name == "--add");
            if names.len() != if add { 3 } else { 1 } {
                usage();
            }
            Cmd::Image
        }
        "recipe" => match args.as_slice() {
            [flag, on, name] if flag == "-t" => {
                target = on.clone();
                names = vec![name.clone()];
                Cmd::Recipe
            }
            _ => usage(),
        },
        "codesign" => Cmd::Codesign,
        "symbolicate" => Cmd::Symbolicate,
        _ => usage(),
    };

    let flags = Flags {
        reverse,
        forbid,
        print_only,
        ninja_only,
    };
    report(run(cmd, &tree, &args, &target, &names, &flags));
}

/// Command-line switches that change what a read-only command prints.
struct Flags {
    reverse: bool,
    forbid: bool,
    print_only: bool,
    /// `forge build --ninja-only`: make the patched source copies, write
    /// build.ninja and stop before ninja runs. `Kernel/make.sh` uses it for
    /// the patched copy of xnu that xnu's own Makefiles then build.
    ninja_only: bool,
}

fn run(
    cmd: Cmd,
    tree: &std::path::Path,
    args: &[String],
    target: &str,
    names: &[String],
    flags: &Flags,
) -> Result<(), String> {
    if !tree.is_dir() {
        return Err(format!(
            "error: E-ROOT: {} is not a directory (forge --root <tree>)",
            tree.display()
        ));
    }
    let manifests = manifest::load_all(tree)?;
    if flags.forbid && cmd == Cmd::Graph {
        let rejected = graph::rejected_edges(&manifests);
        if !rejected.is_empty() {
            for (component, dep) in &rejected {
                println!(
                    "{component} ({}) -> {dep} ({})",
                    manifests[component].layer, manifests[dep].layer
                );
            }
            return Err(format!(
                "error: E-LAYER: {} declared dependency edge(s) violate the layer table",
                rejected.len()
            ));
        }
    }
    let refused = audit::manifest_licenses(&manifests);
    if !refused.is_empty() {
        let lines: Vec<String> = refused
            .iter()
            .map(|r| format!("error: E-LICENSE: {r}"))
            .collect();
        return Err(lines.join("\n"));
    }
    let deps = graph::resolve(&manifests)?;
    license::check(tree, &manifests)?;
    match cmd {
        Cmd::Build => build(tree, &manifests, &deps, target, names, flags),
        Cmd::Flags => print_flags(tree, &manifests, target, names),
        Cmd::Bootstrap => bootstrap::run(tree, args),
        Cmd::Graph => {
            let all: Vec<String> = manifests.keys().cloned().collect();
            scan::check(tree, &manifests, &all)?;
            if names.is_empty() {
                check_targets(manifests.values())?;
            } else {
                let named = names
                    .iter()
                    .filter(|n| manifests.contains_key(n.as_str()))
                    .cloned()
                    .collect();
                let mut selected = Vec::new();
                graph::closure(&deps, &named, &mut selected)?;
                check_targets(selected.iter().map(|name| &manifests[name]))?;
            }
            print_graph(&manifests, &deps, flags.reverse, names)
        }
        Cmd::Shell => shell(tree, &manifests, target, names.first(), flags.print_only),
        Cmd::Audit => audit::license(tree, &manifests).map(|()| {
            println!(
                "license audit OK: {} manifests and every tracked file we own",
                manifests.len()
            )
        }),
        Cmd::AuditSize => audit_size(tree, target),
        // `forge sdk` with no argument merges the SDK tree; with one it is the
        // xcrun-like front end the design names (S03, 05-build-system): the
        // queries makedefs asks, answered from this tree rather than Apple's
        // binary, and `forge sdk <tool> …` to run a stage-1 tool.
        Cmd::Sdk => match names.first().map(String::as_str) {
            None => sdk(tree, &manifests, target),
            Some(_) => xcrun::sdk_front_end(tree, target, names),
        },
        Cmd::Recipe => run_recipe(tree, &manifests, target, &names[0]),
        Cmd::HostInfo => hostinfo::run(tree, names),
        Cmd::Test => {
            let build_host = |name: &str| {
                build(tree, &manifests, &deps, "host", &[name.to_string()], flags)?;
                host_program(tree, &manifests[name])
            };
            let build_target = |name: &str, target: &str| {
                build(tree, &manifests, &deps, target, &[name.to_string()], flags)
            };
            testrun::run(tree, names, &build_host, &build_target)
        }
        Cmd::CheckLinks => links::check(tree, &manifests, target, names),
        Cmd::Image => {
            // `<name>`, or `--add <directory> <name>`.
            let name = names.last().map(String::as_str).unwrap_or("");
            let add = (names.len() == 3).then(|| std::path::Path::new(&names[1]));
            let spec = image::load(tree, name)?;
            let components = spec.components();
            build(tree, &manifests, &deps, target, &components, flags)?;
            let table = flags::target(target).expect("the build checked it");
            if table.format != flags::Format::MachO {
                return Err(format!(
                    "error: E-IMAGE: {target} has no Mach-O programs to put in an image"
                ));
            }
            let order = select_for_target(&manifests, &deps, &components, target)?;
            let build_dir = build_root(tree).join(target);
            let built = image::Built {
                manifests: &manifests,
                order: &order,
                target: table,
                dir: &build_dir,
            };
            image::make(tree, &built, name, &spec, add).map(|_| ())
        }
        Cmd::Codesign => codesign::run(args),
        Cmd::Symbolicate => not_built("S34", "symbolicate"),
    }
}

const EXIT_FAIL: i32 = 1;
const EXIT_NOT_BUILT: i32 = 3;

fn report(result: Result<(), String>) {
    if let Err(message) = result {
        let code = if message.contains("E-NOT-BUILT ") {
            EXIT_NOT_BUILT
        } else {
            EXIT_FAIL
        };
        eprintln!("{message}");
        exit(code);
    }
}

fn select(
    manifests: &BTreeMap<String, manifest::Manifest>,
    deps: &BTreeMap<String, Vec<String>>,
    names: &[String],
) -> Result<Vec<String>, String> {
    let names: Vec<String> = if names.iter().any(|n| n.as_str() == "all") {
        manifests.keys().cloned().collect()
    } else {
        names.to_vec()
    };
    if names.is_empty() {
        return Ok(manifests.keys().cloned().collect());
    }
    let mut selected = std::collections::BTreeSet::new();
    for name in &names {
        if manifests.contains_key(name.as_str()) {
            selected.insert(name.clone());
        } else if graph::is_layer(name) {
            for (comp, m) in manifests {
                if m.layer == *name {
                    selected.insert(comp.clone());
                }
            }
        } else {
            let known: Vec<&String> = manifests.keys().collect();
            let mut layers: Vec<&str> = Vec::new();
            graph::each_layer(|l| layers.push(l));
            return Err(format!(
                "error: no component or layer named '{name}'\n       components: {}\n       layers: {}",
                known.iter().map(|s| s.as_str()).collect::<Vec<_>>().join(", "),
                layers.join(", ")
            ));
        }
    }
    let mut order = Vec::new();
    graph::closure(deps, &selected, &mut order)?;
    Ok(order)
}

/// The build order for `target` (S01: `targets` is checked only for what the
/// command selects). With no names every component is selected, so each one's
/// `targets` must name rows of the target table, and those that support the
/// target are built; a named component, or anything it depends on, that does
/// not support the target is an error.
fn select_for_target(
    manifests: &BTreeMap<String, manifest::Manifest>,
    deps: &BTreeMap<String, Vec<String>>,
    names: &[String],
    target: &str,
) -> Result<Vec<String>, String> {
    let names: Vec<String> = if names.is_empty() {
        check_targets(manifests.values())?;
        // ADR-36: a recipe builds its stage-1 tool where its cache key was made
        // (LLVM's needs the stage0 image), so building everything leaves the
        // recipes out and says so; naming one, or `forge bootstrap`, runs it.
        let recipes: Vec<&str> = manifests
            .values()
            .filter(|m| m.supports(target) && !m.recipe.is_empty())
            .map(|m| m.name.as_str())
            .collect();
        if !recipes.is_empty() {
            eprintln!(
                "forge: not running the recipes of {}; name them or use forge bootstrap",
                recipes.join(", ")
            );
        }
        manifests
            .values()
            .filter(|m| m.supports(target) && m.recipe.is_empty())
            .map(|m| m.name.clone())
            .collect()
    } else {
        names.to_vec()
    };
    if names.is_empty() {
        return Ok(Vec::new());
    }
    let order = select(manifests, deps, &names)?;
    check_targets(order.iter().map(|name| &manifests[name]))?;
    for name in &order {
        let m = &manifests[name];
        if !m.supports(target) {
            return Err(format!(
                "error: {} does not support target {target}\n       targets: {}",
                m.name,
                m.targets.join(", ")
            ));
        }
    }
    Ok(order)
}

/// S01: a selected component's `targets` and `[flags.<target>]` tables name
/// rows of the target table. A typo there is an error, not a component that
/// silently supports nothing or flags that never reach a build.
fn check_targets<'a>(
    selected: impl IntoIterator<Item = &'a manifest::Manifest>,
) -> Result<(), String> {
    for m in selected {
        let unknown = |t: &&String| flags::target(t).is_none();
        if let Some(t) = m.targets.iter().find(unknown) {
            return Err(format!(
                "error: E-SCHEMA: {}: unknown target '{t}' in targets (S01 target table)",
                m.name
            ));
        }
        if let Some(t) = m.flags.keys().find(unknown) {
            return Err(format!(
                "error: E-SCHEMA: {}: unknown target '{t}' in flags (S01 target table)",
                m.name
            ));
        }
    }
    Ok(())
}

fn build(
    tree: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    deps: &BTreeMap<String, Vec<String>>,
    target: &str,
    names: &[String],
    flags: &Flags,
) -> Result<(), String> {
    let Some(table) = flags::target(target) else {
        return Err(format!(
            "error: E-SCHEMA: unknown target '{target}' (S01 target table)"
        ));
    };
    if names == ["sdk"] && !manifests.contains_key("sdk") {
        return not_built(
            "S03",
            "the SDK assembler (Tools/forge/src/sdk.rs; S03, GAP-29)",
        );
    }
    if target == "riscv64-graphyx" {
        // ADR-03: riscv64 user space needs the LLVM patch that adds a Mach-O
        // riscv64 target; clang would otherwise emit ELF for an unknown OS.
        return not_built("S08", "the riscv64 Mach-O target (ADR-03)");
    }
    // The build works from the tree's real path, which stays right whatever
    // directory ninja runs from.
    let tree = &std::fs::canonicalize(tree)
        .map_err(|e| format!("error: E-ROOT: {}: {e}", tree.display()))?;
    audit::license(tree, manifests)?;
    let order = select_for_target(manifests, deps, names, target)?;
    scan::check(tree, manifests, &order)?;
    let (recipes, order): (Vec<String>, Vec<String>) = order.into_iter().partition(|name| {
        let m = &manifests[name];
        !m.recipe.is_empty() && m.kind != recipe::KIND
    });
    host::recipe_build(tree, recipes.iter().map(|name| &manifests[name]))?;
    let (cargo, order): (Vec<String>, Vec<String>) = order
        .into_iter()
        .partition(|name| !manifests[name].cargo.is_empty());
    for name in &cargo {
        host::cargo_build(tree, &manifests[name])?;
    }
    if order.is_empty() {
        return Ok(());
    }
    let path = std::env::var_os("PATH").unwrap_or_default();
    if let Some(m) = needs_unbuilt_ld64(manifests, &order, table, &path) {
        return Err(format!(
            "error: E-NOT-BUILT S02: Apple ld64 (stage 1, W1) is not built yet; {} (kind {}) links with it",
            m.name, m.kind
        ));
    }
    let build_dir = build_root(tree).join(target);
    // Every compile names the sysroot, which a build whose components stage
    // nothing would otherwise never create.
    std::fs::create_dir_all(build_dir.join(flags::SYSROOT))
        .map_err(|e| format!("error: create build dir: {e}"))?;
    let mut source_dirs = BTreeMap::new();
    for name in &order {
        if let Some(dir) = patched_source(tree, &build_dir, &manifests[name])? {
            source_dirs.insert(name.clone(), dir);
        }
    }
    let ar = archiver();
    ninja::set_build_dir(&build_dir, tree);
    if let Some(dir) = clang_builtin_include() {
        ninja::set_clang_include(dir);
    }
    let mut emitted = ninja::emit(tree, manifests, &order, table, &source_dirs, &ar)?;
    let forge = std::env::current_exe().map_err(|e| format!("error: locate forge: {e}"))?;
    let forge_path = forge.display().to_string();
    emitted.text = format!(
        "forge = {}\n{}",
        ninja::shell_words(std::slice::from_ref(&forge_path))?,
        emitted.text
    );
    write_if_changed(&build_dir.join("build.ninja"), &emitted.text)?;
    if flags.ninja_only {
        return Ok(());
    }
    run_ninja(&build_dir)?;
    check_links(manifests, table, &build_dir, &emitted.links)
}

/// `forge flags`: the code-generation flags of each named component's C-family
/// compiles for `target` (ADR-762), taken from the same edges `forge build`
/// writes. One line for the flags most of its files have, with `*` for the
/// file, then one for each file that differs:
///
///     <component> <target> <file> <flag>...
fn print_flags(
    tree: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &str,
    names: &[String],
) -> Result<(), String> {
    let Some(table) = flags::target(target) else {
        return Err(format!(
            "error: E-SCHEMA: unknown target '{target}' (S01 target table)"
        ));
    };
    let tree = &std::fs::canonicalize(tree)
        .map_err(|e| format!("error: E-ROOT: {}: {e}", tree.display()))?;
    let build_dir = build_root(tree).join(target);
    ninja::set_build_dir(&build_dir, tree);
    for name in names {
        let Some(m) = manifests.get(name) else {
            return Err(format!("error: E-SCHEMA: no component named '{name}'"));
        };
        if !m.supports(target) {
            return Err(format!("error: E-SCHEMA: {name} is not built for {target}"));
        }
        // A vendored tree with patches is compiled from its patched copy,
        // which may hold files the pinned tree lacks.
        let mut source_dirs = BTreeMap::new();
        if let Some(dir) = patched_source(tree, &build_dir, m)? {
            source_dirs.insert(name.clone(), dir);
        }
        let compiles = ninja::compiles(tree, manifests, name, table, &source_dirs)?;
        for line in flag_lines(table, name, &compiles) {
            println!("{line}");
        }
    }
    Ok(())
}

/// The lines `forge flags` prints for one component.
fn flag_lines(table: &flags::Target, name: &str, compiles: &[ninja::Compile]) -> Vec<String> {
    let base = table.compile_flags(flags::SYSROOT);
    // (what the line calls the file, its code-generation flags)
    let mut files: Vec<(String, String)> = Vec::new();
    for c in compiles
        .iter()
        .filter(|c| c.component == name && matches!(c.rule, "cc" | "cxx" | "objc" | "objcxx"))
    {
        let words = base
            .split(' ')
            .chain([c.optimize])
            .chain(c.cflags.iter().map(String::as_str))
            .filter(|w| !w.is_empty());
        // A variant compiles a source a second time; the object tells them apart.
        let file = match c.object.split_once("/variants/") {
            Some((_, rest)) if !c.source.is_empty() => {
                format!(
                    "{}@{}",
                    c.source,
                    rest.split('/').next().unwrap_or_default()
                )
            }
            _ if c.source.is_empty() => c.object.clone(),
            _ => c.source.clone(),
        };
        files.push((file, flags::codegen(words).join(" ")));
    }
    let mut count: BTreeMap<&str, usize> = BTreeMap::new();
    for (_, f) in &files {
        *count.entry(f).or_default() += 1;
    }
    // The first of the most frequent, so the choice does not hang on a map's order.
    let most = count.values().copied().max().unwrap_or(0);
    let Some(common) = files
        .iter()
        .map(|(_, f)| f.as_str())
        .find(|f| count[f] == most)
    else {
        return Vec::new();
    };
    let mut lines = vec![format!("{name} {} * {common}", table.name)];
    for (file, f) in files.iter().filter(|(_, f)| f != common) {
        lines.push(format!("{name} {} {file} {f}", table.name));
    }
    lines
}

/// The first selected component whose link needs Apple ld64 while no `ld64`
/// is on `path`. ld64.lld has no `-kext` (ADR-04); ld64 is a stage-1 tool
/// from W1 (S02), so until then such a build is E-NOT-BUILT, not a failure.
/// A component declared `incomplete` with no sources is carried, not built,
/// so it neither links nor waits for ld64.
fn needs_unbuilt_ld64<'a>(
    manifests: &'a BTreeMap<String, manifest::Manifest>,
    order: &[String],
    target: &flags::Target,
    path: &std::ffi::OsStr,
) -> Option<&'a manifest::Manifest> {
    if std::env::split_paths(path).any(|dir| dir.join("ld64").is_file()) {
        return None;
    }
    order.iter().map(|name| &manifests[name]).find(|m| {
        !(m.state == "incomplete" && m.sources.is_empty())
            && (target
                .link(&m.kind)
                .is_some_and(|link| link.split_whitespace().next() == Some("ld64"))
                || (target.format == flags::Format::MachO && !m.deps.upward.is_empty()))
    })
}

/// The patched copy a component builds from when its `source_root` lies in a
/// vendored tree with a patch series (S01): `build/<target>/<name>/src/`, or
/// the matching subdirectory of it.
fn patched_source(
    tree: &std::path::Path,
    build_dir: &std::path::Path,
    m: &manifest::Manifest,
) -> Result<Option<std::path::PathBuf>, String> {
    if m.source_root.is_empty() {
        return Ok(None);
    }
    let Some(pin) = vendors::pin_for(tree, &m.source_root)? else {
        return Ok(None);
    };
    if pin.patches.is_empty() {
        return Ok(None);
    }
    let dest = build_dir.join(&m.name).join("src");
    patch::copy(tree, &pin, &dest)?;
    match std::path::Path::new(&m.source_root).strip_prefix(&pin.path) {
        Ok(sub) if !sub.as_os_str().is_empty() => Ok(Some(dest.join(sub))),
        _ => Ok(Some(dest)),
    }
}

/// The program `forge build -t host` made for a component.
fn host_program(
    tree: &std::path::Path,
    m: &manifest::Manifest,
) -> Result<std::path::PathBuf, String> {
    let host = flags::target("host").expect("the table has a host row");
    if !m.cargo.is_empty() {
        return Ok(host::binary(tree, m));
    }
    ninja::output_path(m, host)
        .map(|rel| build_root(tree).join("host").join(rel))
        .ok_or_else(|| {
            format!(
                "error: {}: kind '{}' builds no host program",
                m.name, m.kind
            )
        })
}

/// The S02 Mach-O assertion over every link output of a Darwin target, run
/// each build, so an output left by an earlier run is judged again too.
fn check_links(
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &flags::Target,
    build_dir: &std::path::Path,
    links: &[(String, String)],
) -> Result<(), String> {
    if target.format != flags::Format::MachO {
        return Ok(());
    }
    let Some(cpu) = macho::cpu(target.arch) else {
        return Ok(());
    };
    for (name, path) in links {
        let m = &manifests[name];
        let Some(filetype) = macho::filetype(&m.kind) else {
            continue;
        };
        let expect = macho::Expect {
            cpu,
            filetype,
            build_version: m.kind != "kext" && m.layer != "kernel",
            dylinker: m.kind == "dynamic-linker",
        };
        macho::check(&build_dir.join(path), &expect)?;
        println!("mach-o ok: {path} (MH_{filetype}, {cpu})");
    }
    Ok(())
}

/// Rewrites a generated file only when its bytes change, so ninja's view of
/// what is up to date survives a run that changed nothing.
fn write_if_changed(path: &std::path::Path, text: &str) -> Result<(), String> {
    if std::fs::read(path).ok().as_deref() == Some(text.as_bytes()) {
        return Ok(());
    }
    std::fs::write(path, text).map_err(|e| format!("error: write {}: {e}", path.display()))
}

/// The archiver named in the ninja file and probed before a build: `llvm-ar`
/// when PATH has it, otherwise the newest versioned one, because a
/// distribution may ship `llvm-ar-21` and no unversioned `llvm-ar`.
fn archiver() -> String {
    for name in [
        "llvm-ar",
        "llvm-ar-21",
        "llvm-ar-20",
        "llvm-ar-19",
        "llvm-ar-18",
    ] {
        if std::process::Command::new(name)
            .arg("--version")
            .output()
            .is_ok()
        {
            return name.to_string();
        }
    }
    "llvm-ar".to_string()
}

/// The clang on PATH's own include directory (its builtin headers: stddef.h,
/// stdarg.h, intrinsics). None when clang cannot be run, as in a unit test.
fn clang_builtin_include() -> Option<String> {
    let out = std::process::Command::new("clang")
        .arg("-print-resource-dir")
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    let dir = String::from_utf8(out.stdout).ok()?;
    let dir = dir.trim();
    (!dir.is_empty()).then(|| format!("{dir}/include"))
}

fn run_ninja(build_dir: &std::path::Path) -> Result<(), String> {
    let ar = archiver();
    for tool in ["ninja", "clang", ar.as_str(), "ld.lld"] {
        if std::process::Command::new(tool)
            .arg("--version")
            .output()
            .is_err()
        {
            return Err(format!(
                "error: {tool} not found on PATH (the build uses clang, lld and llvm-ar only)"
            ));
        }
    }
    // ninja prints a failed edge's output on its stdout, which forge passes on
    // line by line and reads for a failure it can name.
    let mut child = std::process::Command::new("ninja")
        .arg("-C")
        .arg(build_dir)
        .stdout(std::process::Stdio::piped())
        .spawn()
        .map_err(|e| format!("error: cannot run ninja: {e}"))?;
    let mut output = String::new();
    if let Some(out) = child.stdout.take() {
        use std::io::BufRead;
        for line in std::io::BufReader::new(out).lines().map_while(Result::ok) {
            println!("{line}");
            output.push_str(&line);
            output.push('\n');
        }
    }
    let status = child
        .wait()
        .map_err(|e| format!("error: cannot run ninja: {e}"))?;
    if !status.success() {
        if let Some(named) = named_link_failure(&output) {
            return Err(named);
        }
        return Err(format!(
            "error: ninja failed in {} with {}",
            build_dir.display(),
            status
        ));
    }
    Ok(())
}

/// A link failure forge can explain: a program without `main`, or one that
/// says it enters elsewhere and does not define that (`-e` in its ldflags).
fn named_link_failure(output: &str) -> Option<String> {
    let lines: Vec<&str> = output.lines().collect();
    lines
        .windows(2)
        .filter(|w| w[1].contains("referenced by the entry point"))
        .find_map(|w| w[0].split_once("undefined symbol: "))
        .map(|(_, symbol)| {
            format!("error: E-ENTRY: the program enters at {symbol}, which it does not define")
        })
}

fn print_graph(
    manifests: &BTreeMap<String, manifest::Manifest>,
    deps: &BTreeMap<String, Vec<String>>,
    reverse: bool,
    only: &[String],
) -> Result<(), String> {
    for line in graph_lines(manifests, deps, reverse, only) {
        println!("{line}");
    }
    for name in only {
        if !manifests.contains_key(name) {
            return Err(format!("error: E-SCHEMA: no component named '{name}'"));
        }
    }
    Ok(())
}

/// `forge graph`: each component with its layer and deps, or with `--reverse`
/// each component that something depends on, with its dependents.
fn graph_lines(
    manifests: &BTreeMap<String, manifest::Manifest>,
    deps: &BTreeMap<String, Vec<String>>,
    reverse: bool,
    only: &[String],
) -> Vec<String> {
    let wanted = |comp: &str| only.is_empty() || only.iter().any(|n| n == comp);
    let mut lines = Vec::new();
    if reverse {
        let mut rdeps: BTreeMap<&str, Vec<&str>> = BTreeMap::new();
        for (comp, ds) in deps {
            for d in ds {
                rdeps.entry(d.as_str()).or_default().push(comp.as_str());
            }
        }
        for (comp, ds) in &rdeps {
            if wanted(comp) {
                lines.push(format!("{comp} <- {}", ds.join(" ")));
            }
        }
    } else {
        for (comp, ds) in deps {
            if !wanted(comp) {
                continue;
            }
            let layer = &manifests[comp].layer;
            if ds.is_empty() {
                lines.push(format!("{comp} ({layer})"));
            } else {
                lines.push(format!("{comp} ({layer}) -> {}", ds.join(" ")));
            }
        }
    }
    lines
}

/// `MakeInc.cmd:106,111` assigns `XCRUN = /usr/bin/xcrun` with no PATH lookup.
/// The shell hands makedefs this instead: the binary that answers the four
/// queries natively, so no `/usr/bin/xcrun` has to exist on the host.
fn xcrun_env(forge: &std::path::Path) -> (&'static str, String) {
    ("XCRUN", format!("{} sdk", forge.display()))
}

fn shell(
    tree: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &str,
    name: Option<&String>,
    print_only: bool,
) -> Result<(), String> {
    let comp = name.cloned().unwrap_or_else(|| "hello".to_string());
    if !manifests.contains_key(&comp) {
        return Err(format!("error: no component named '{comp}'"));
    }
    check_targets(std::iter::once(&manifests[&comp]))?;
    let Some(table) = flags::target(target) else {
        return Err(format!(
            "error: E-SCHEMA: unknown target '{target}' (S01 target table)"
        ));
    };
    let build_dir = build_root(tree).join(target);
    let mut env = shell_env(manifests, &manifests[&comp], table, &build_dir);
    let forge = std::env::current_exe().map_err(|e| format!("error: locate forge: {e}"))?;
    env.push(xcrun_env(&forge));
    if print_only {
        for (k, v) in &env {
            println!("export {k}={v}");
        }
        return Ok(());
    }
    let shell = std::env::var("SHELL").unwrap_or_else(|_| String::from("/bin/sh"));
    println!("[{} {target}] $ ninja -C $BUILD_DIR", comp);
    let status = std::process::Command::new(&shell)
        .envs(env.iter().map(|(k, v)| (*k, v.as_str())))
        .current_dir(tree.join(&manifests[&comp].dir))
        .status()
        .map_err(|e| format!("error: run {shell}: {e}"))?;
    if status.success() {
        Ok(())
    } else {
        Err(format!("error: {shell} exited with {status}"))
    }
}

/// `forge shell`'s compile environment for `m`: the flag table's compile flags
/// and the same per-dep sysroot `-I` and `-L` its build edges carry.
fn shell_env(
    manifests: &BTreeMap<String, manifest::Manifest>,
    m: &manifest::Manifest,
    table: &flags::Target,
    build_dir: &std::path::Path,
) -> Vec<(&'static str, String)> {
    let sysroot = build_dir.join(flags::SYSROOT);
    let (include, lib) = ninja::dep_dirs(m, manifests);
    let under_build = |dir: &String| build_dir.join(dir).display().to_string();
    let mut cflags = vec![table.compile_flags(&sysroot.display().to_string())];
    cflags.extend(include.iter().map(|d| format!("-I{}", under_build(d))));
    let ldflags: Vec<String> = lib
        .iter()
        .map(|d| format!("-L{}", under_build(d)))
        .collect();
    let mut env = vec![
        ("CC", String::from("clang")),
        ("CFLAGS", cflags.join(" ").trim_start().to_string()),
        ("LDFLAGS", ldflags.join(" ")),
        ("BUILD_DIR", build_dir.display().to_string()),
    ];
    // makedefs asks `sw_vers` for this only when it has no origin
    // (MakeInc.cmd:358); exporting it is what keeps Apple's binary out of the
    // build.
    env.extend(hostinfo::environment());
    env
}

/// Puts a copy of `from` at `to` with `from`'s mode, unless a regular file
/// with the same bytes is already there. The copy is written beside `to` and
/// renamed over it, so a reader never sees half a file and a symlink at `to`
/// is replaced, not written through.
fn stage(from: &std::path::Path, to: &std::path::Path) -> Result<(), String> {
    let meta =
        std::fs::metadata(from).map_err(|e| format!("error: stage {}: {e}", from.display()))?;
    if meta.is_dir() {
        return stage_tree(from, to);
    }
    stage_file(from, to).map(|_| ())
}

/// `stage` of one file; true when it wrote the copy.
fn stage_file(from: &std::path::Path, to: &std::path::Path) -> Result<bool, String> {
    let failed =
        |path: &std::path::Path, e: std::io::Error| format!("error: stage {}: {e}", path.display());
    let bytes = std::fs::read(from).map_err(|e| failed(from, e))?;
    let mode = std::fs::metadata(from)
        .map_err(|e| failed(from, e))?
        .permissions();
    let same = std::fs::symlink_metadata(to).is_ok_and(|m| {
        m.file_type().is_file()
            && m.permissions() == mode
            && std::fs::read(to).is_ok_and(|old| old == bytes)
    });
    if same {
        return Ok(false);
    }
    let name = to
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default();
    let temp = to.with_file_name(format!(".{name}.forge-stage-{}", std::process::id()));
    std::fs::write(&temp, &bytes).map_err(|e| failed(&temp, e))?;
    std::fs::set_permissions(&temp, mode).map_err(|e| failed(&temp, e))?;
    std::fs::rename(&temp, to).map_err(|e| failed(to, e))?;
    Ok(true)
}

/// `forge stage` of a directory: every file below `from` lands at the same
/// relative path below `to`, and anything in `to` the source no longer has
/// (a file or a whole directory) is removed. ninja knows the copy by the mtime
/// of `to` alone, which a change further down leaves as it was, so any change
/// sets it and a run that changes nothing does not.
fn stage_tree(root: &std::path::Path, to: &std::path::Path) -> Result<(), String> {
    let mut changed = false;
    let mirrored = mirror_tree(root, to, &mut changed);
    if changed {
        // Also after a failure: the next run may find nothing left to change.
        std::fs::File::open(to)
            .and_then(|dir| dir.set_modified(std::time::SystemTime::now()))
            .map_err(|e| format!("error: stage {}: {e}", to.display()))?;
    }
    mirrored
}

fn mirror_tree(
    root: &std::path::Path,
    to: &std::path::Path,
    changed: &mut bool,
) -> Result<(), String> {
    let failed =
        |path: &std::path::Path, e: std::io::Error| format!("error: stage {}: {e}", path.display());
    // What the copy holds, by relative path: true for a directory. A directory
    // sorts before what is in it.
    let mut present: BTreeMap<std::path::PathBuf, bool> = BTreeMap::new();
    let mut pending = vec![root.to_path_buf()];
    // The copy may lie below what it copies (a BUILD_DIR under `.scratch/` of the
    // tree that is staged), and a link may lead back up. A directory is
    // entered once, by its real path; the copy itself and every `.scratch` are
    // not entered at all, or each run would copy the runs before it.
    let real = |path: &std::path::Path| std::fs::canonicalize(path).ok();
    let mut entered: std::collections::BTreeSet<std::path::PathBuf> =
        std::collections::BTreeSet::new();
    entered.extend(real(root));
    entered.extend(real(to));
    while let Some(dir) = pending.pop() {
        for entry in std::fs::read_dir(&dir).map_err(|e| failed(&dir, e))? {
            let path = entry.map_err(|e| failed(&dir, e))?.path();
            let is_dir = path.is_dir();
            if is_dir {
                let scratch = path.file_name().is_some_and(|name| name == ".scratch");
                let again = real(&path).is_none_or(|real| !entered.insert(real));
                if scratch || again {
                    continue;
                }
            }
            let rel = path.strip_prefix(root).unwrap_or(&path).to_path_buf();
            present.insert(rel, is_dir);
            if is_dir {
                pending.push(path);
            }
        }
    }
    std::fs::create_dir_all(to).map_err(|e| failed(to, e))?;
    // First, so that a file can take the place of a directory and the reverse.
    prune_staged(to, to, &present, changed)?;
    for (rel, is_dir) in &present {
        let there = to.join(rel);
        if !is_dir {
            *changed |= stage_file(&root.join(rel), &there)?;
        } else if !there.is_dir() {
            std::fs::create_dir(&there).map_err(|e| failed(&there, e))?;
            *changed = true;
        }
    }
    Ok(())
}

/// Removes what `present` does not name, or names as the other of file and
/// directory. A symlink is never a directory here, so nothing outside `to` is
/// reached through one.
fn prune_staged(
    to: &std::path::Path,
    dir: &std::path::Path,
    present: &BTreeMap<std::path::PathBuf, bool>,
    changed: &mut bool,
) -> Result<(), String> {
    let failed =
        |path: &std::path::Path, e: std::io::Error| format!("error: stage {}: {e}", path.display());
    for entry in std::fs::read_dir(dir).map_err(|e| failed(dir, e))? {
        let entry = entry.map_err(|e| failed(dir, e))?;
        let path = entry.path();
        let is_dir = entry.file_type().map_err(|e| failed(&path, e))?.is_dir();
        let rel = path.strip_prefix(to).unwrap_or(&path);
        if present.get(rel) == Some(&is_dir) {
            if is_dir {
                prune_staged(to, &path, present, changed)?;
            }
            continue;
        }
        if is_dir {
            std::fs::remove_dir_all(&path).map_err(|e| failed(&path, e))?;
        } else {
            std::fs::remove_file(&path).map_err(|e| failed(&path, e))?;
        }
        *changed = true;
    }
    Ok(())
}

fn stub_lib(arch: &str, from: &str, to: &std::path::Path) -> Result<(), String> {
    let failed =
        |path: &std::path::Path, e: std::io::Error| format!("error: stub {}: {e}", path.display());
    let text = std::fs::read_to_string(from).map_err(|e| format!("error: stub {from}: {e}"))?;
    let bytes = macho::stub_dylib(&text, arch)?;
    if std::fs::read(to).is_ok_and(|old| old == bytes) {
        return Ok(());
    }
    let name = to
        .file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default();
    let temp = to.with_file_name(format!(".{name}.forge-stub-{}", std::process::id()));
    std::fs::write(&temp, &bytes).map_err(|e| failed(&temp, e))?;
    std::fs::rename(&temp, to).map_err(|e| failed(to, e))
}

/// What a part of the sysroot can hold, and so what `forge sdk` merges.
const SDK_ROOTS: [&str; 2] = ["usr", "System"];

/// Merges each component's part of `build/<target>/sysroot/` into
/// `sysroot/usr/` and `sysroot/System/`: the headers, libraries and frameworks
/// the build staged, at the paths dependents saw them, as the one tree an SDK
/// (S03) is made from. Builds never read the merged tree.
fn sdk(
    tree: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &str,
) -> Result<(), String> {
    sdk_in(&build_root(tree), manifests, target)
}

/// `sdk` with the build root (`build_root`'s answer) passed in, so a caller
/// such as a test names its own outputs instead of reading `BUILD_DIR`.
fn sdk_in(
    build: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &str,
) -> Result<(), String> {
    if flags::target(target).is_none() {
        return Err(format!(
            "error: E-SCHEMA: unknown target '{target}' (S01 target table)"
        ));
    }
    if let Some(name) = SDK_ROOTS.iter().find(|r| manifests.contains_key(**r)) {
        return Err(format!(
            "error: E-SCHEMA: a component named {name} stages into sysroot/{name}/, where forge sdk merges every component",
        ));
    }
    let sysroot = build.join(target).join(flags::SYSROOT);
    // A fresh tree each run, swapped in at the end, so a header gone from
    // the staged parts is gone from the SDK too. The tree it replaces is
    // renamed aside, not deleted (AGENTS.md): each run leaves one
    // `.usr-<run>` and one `.System-<run>` under the generated build/. No
    // component can stage into these (both names are refused above, and a
    // component name never starts with a dot).
    let run = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or_default();
    let run = format!("{}-{run}", std::process::id());
    let mut merged: BTreeMap<String, &str> = BTreeMap::new();
    for root in SDK_ROOTS {
        let fresh = sysroot.join(format!(".{root}-merge-{run}"));
        merge_parts(&sysroot, root, &fresh, manifests, &|_| false, &mut merged)?;
    }
    for root in SDK_ROOTS {
        let (fresh, whole) = (
            sysroot.join(format!(".{root}-merge-{run}")),
            sysroot.join(root),
        );
        if whole.exists() {
            let old = sysroot.join(format!(".{root}-{run}"));
            std::fs::rename(&whole, &old)
                .map_err(|e| format!("error: move {} aside: {e}", whole.display()))?;
        }
        std::fs::rename(&fresh, &whole)
            .map_err(|e| format!("error: install {}: {e}", whole.display()))?;
    }
    // The Apple-shaped presentation of the same tree: framework bundles with
    // Versions/A, module maps and Info.plists, and the SDKSettings a
    // compiler's -isysroot reads. Both views live in one sysroot, so nothing
    // can drift between them (G-2).
    let bundles = sdkfw::framework_bundles(&sysroot, manifests)?;
    sdkfw::write_sdk_settings(&sysroot)?;
    let seam = sdkfw::write_libsystem_tbd(&sysroot)?;
    let sdk_link = build.join("sdk");
    let sdk_dir = sdk_link.join(format!("graphyx-{}.sdk", sdkfw::GENERATION));
    if let Some(parent) = sdk_dir.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
    }
    if sdk_dir.symlink_metadata().is_ok() {
        std::fs::remove_file(&sdk_dir)
            .map_err(|e| format!("error: refresh {}: {e}", sdk_dir.display()))?;
    }
    std::os::unix::fs::symlink(&sysroot, &sdk_dir)
        .map_err(|e| format!("error: link {}: {e}", sdk_dir.display()))?;
    let headers = merged
        .keys()
        .filter(|r| r.starts_with("usr/include/"))
        .count();
    let libs = merged.keys().filter(|r| r.starts_with("usr/lib/")).count();
    println!(
        "sdk: {headers} headers and {libs} libraries in {}; {} framework bundle{}; \
         {seam} libSystem symbols; {}",
        sysroot.display(),
        bundles.len(),
        if bundles.len() == 1 { "" } else { "s" },
        sdk_dir.display()
    );
    Ok(())
}

/// The run that an `upstream` component's ninja edge asks for (ADR-565). Its SDK has the parts
/// of the component's dependencies only, so an undeclared one is missing and not found by luck.
fn run_recipe(
    tree: &std::path::Path,
    manifests: &BTreeMap<String, manifest::Manifest>,
    target: &str,
    name: &str,
) -> Result<(), String> {
    let m = manifests
        .get(name)
        .filter(|m| m.kind == recipe::KIND)
        .ok_or_else(|| {
            format!(
                "error: E-USAGE: no component '{name}' of kind '{}'",
                recipe::KIND
            )
        })?;
    let table = flags::target(target)
        .ok_or_else(|| format!("error: E-SCHEMA: unknown target '{target}' (S01 target table)"))?;
    let tree = &std::fs::canonicalize(tree)
        .map_err(|e| format!("error: E-ROOT: {}: {e}", tree.display()))?;
    let parts: BTreeMap<String, manifest::Manifest> = recipe::closure(m, manifests)
        .into_iter()
        .map(|name| (name.to_string(), manifests[name].clone()))
        .collect();
    let build = build_root(tree).join(target);
    let staged = build.join(flags::SYSROOT);
    let headers = |whole: &std::path::Path, leave: recipe::Leave| {
        let mut merged = BTreeMap::new();
        for root in SDK_ROOTS {
            merge_parts(&staged, root, &whole.join(root), &parts, leave, &mut merged)?;
        }
        sdkfw::write_sdk_settings(whole)
    };
    let hooks = recipe::Hooks {
        headers: &headers,
        keep: &stage,
        vendors: &|names| vendors::only(tree, names),
    };
    recipe::run(tree, &build, m, manifests, table, &hooks)
}

/// Copies the `root` directory of every component's part to `fresh`, without the files
/// that `leave` is true for. `merged` says which component each file came from.
fn merge_parts<'a>(
    sysroot: &std::path::Path,
    root: &str,
    fresh: &std::path::Path,
    manifests: &'a BTreeMap<String, manifest::Manifest>,
    leave: recipe::Leave,
    merged: &mut BTreeMap<String, &'a str>,
) -> Result<(), String> {
    std::fs::create_dir_all(fresh)
        .map_err(|e| format!("error: create {}: {e}", fresh.display()))?;
    let mut staged = Vec::new();
    let mut links = BTreeMap::new();
    for name in manifests.keys() {
        let part = sysroot.join(name).join(root);
        if !part.is_dir() {
            continue;
        }
        let mut files = Vec::new();
        collect_files(&part, &part, &mut files)?;
        for rel in files {
            let src = part.join(&rel);
            if leave(&src) {
                continue;
            }
            if std::fs::symlink_metadata(&src).is_ok_and(|m| m.file_type().is_symlink()) {
                let target = std::fs::read_link(&src)
                    .map_err(|e| format!("error: read link {}: {e}", src.display()))?;
                links.insert(rel.clone(), target);
            }
            staged.push((name, src, rel));
        }
    }
    for (name, src, rel) in staged {
        let rel = through_links(&rel, &links)?;
        let whole = format!("{root}/{rel}");
        let dst = fresh.join(&rel);
        if let Some(&other) = merged.get(&whole) {
            // Two components that build one source directory (source_root)
            // export the same files; the copy already merged is this one.
            if manifests[other].source_dir() == manifests[name].source_dir()
                && std::fs::read(&dst).ok() == std::fs::read(&src).ok()
            {
                continue;
            }
            return Err(format!(
                "error: E-SCHEMA: {other} and {name} both stage {whole}"
            ));
        }
        if let Some(parent) = dst.parent() {
            std::fs::create_dir_all(parent)
                .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
        }
        if let Some(target) = links.get(&rel) {
            std::os::unix::fs::symlink(target, &dst)
                .map_err(|e| format!("error: link {}: {e}", dst.display()))?;
        } else {
            std::fs::copy(&src, &dst)
                .map_err(|e| format!("error: install {}: {e}", src.display()))?;
        }
        merged.insert(whole, name);
    }
    Ok(())
}

/// The path of a file when a directory above it is a link in another part. A
/// framework's library stages `X.framework/Headers` as a link into its version,
/// and the headers stage files below that name, so they belong in the version.
fn through_links(
    rel: &str,
    links: &BTreeMap<String, std::path::PathBuf>,
) -> Result<String, String> {
    use std::path::{Component, Path, PathBuf};
    let mut path = PathBuf::from(rel);
    // As many links as macOS follows in one path (MAXSYMLINKS).
    for _ in 0..32 {
        let link = path.ancestors().skip(1).find_map(|dir| {
            let target = links.get(dir.to_str()?)?;
            Some((dir.to_path_buf(), target))
        });
        let Some((dir, target)) = link else {
            return Ok(path.to_string_lossy().into_owned());
        };
        let rest = path.strip_prefix(&dir).unwrap_or(Path::new(""));
        let mut whole = dir.parent().unwrap_or(Path::new("")).to_path_buf();
        for part in target.components().chain(rest.components()) {
            match part {
                Component::Normal(name) => whole.push(name),
                Component::CurDir => {}
                Component::ParentDir if whole.pop() => {}
                _ => {
                    return Err(format!(
                        "error: E-SCHEMA: {rel} goes through {}, a link out of the SDK",
                        dir.display()
                    ))
                }
            }
        }
        path = whole;
    }
    Err(format!(
        "error: E-SCHEMA: {rel} goes through a loop of links"
    ))
}

fn collect_files(
    root: &std::path::Path,
    dir: &std::path::Path,
    out: &mut Vec<String>,
) -> Result<(), String> {
    let entries =
        std::fs::read_dir(dir).map_err(|e| format!("error: read {}: {e}", dir.display()))?;
    for entry in entries.flatten() {
        let path = entry.path();
        let link = std::fs::symlink_metadata(&path).is_ok_and(|m| m.file_type().is_symlink());
        if path.is_dir() && !link {
            collect_files(root, &path, out)?;
        } else if let Ok(rel) = path.strip_prefix(root) {
            out.push(rel.display().to_string());
        }
    }
    Ok(())
}

/// Reported sizes of this target's build outputs, so a change that doubles a
/// binary is visible (GAP-06).
fn audit_size(tree: &std::path::Path, target: &str) -> Result<(), String> {
    let build_dir = build_root(tree).join(target);
    if !build_dir.is_dir() {
        return Err(format!(
            "error: nothing built for {target} ({} does not exist)",
            build_dir.display()
        ));
    }
    let mut rows: Vec<(String, u64)> = Vec::new();
    let mut total = 0;
    for entry in std::fs::read_dir(&build_dir)
        .map_err(|e| format!("error: read {}: {e}", build_dir.display()))?
        .flatten()
    {
        let path = entry.path();
        if !path.is_dir() || path.file_name().map(|n| n == "nobuild").unwrap_or(false) {
            continue;
        }
        for file in std::fs::read_dir(&path)
            .map_err(|e| format!("error: read {}: {e}", path.display()))?
            .flatten()
        {
            let file = file.path();
            if file.is_dir() {
                continue;
            }
            let size = std::fs::metadata(&file).map(|m| m.len()).unwrap_or(0);
            total += size;
            rows.push((file.display().to_string(), size));
        }
    }
    rows.sort();
    for (path, size) in &rows {
        println!("{size:>10}  {path}");
    }
    println!("{total:>10}  total ({target})");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `forge flags`: the flags most files have under `*`, then the files that
    /// differ; only how the code is compiled, and only C-family compiles.
    #[test]
    fn flag_lines_give_the_common_flags_and_the_files_that_differ() {
        let compile =
            |source: &str, object: &str, rule, optimize, cflags: &[&str]| ninja::Compile {
                component: String::from("libx"),
                rule,
                source: source.to_string(),
                object: object.to_string(),
                optimize,
                cflags: cflags.iter().map(|w| w.to_string()).collect(),
            };
        let kernel = ["-DKERNEL", "-mno-red-zone", "-Iinclude"];
        let mut compiles = vec![
            compile("a.c", "libx/a.c.o", "cc", "-O2", &kernel),
            compile("b.c", "libx/b.c.o", "cc", "-O2", &kernel),
            compile("hot.c", "libx/hot.c.o", "cc", "-O3", &kernel),
            compile(
                "a.c",
                "libx/variants/v1/a.c.o",
                "cc",
                "-O2",
                &["-mno-red-zone", "-g"],
            ),
            compile("entry.s", "libx/entry.s.o", "ascpp", "-O2", &["-DASM"]),
        ];
        compiles.push(ninja::Compile {
            component: String::from("other"),
            ..compile("z.c", "other/z.c.o", "cc", "-Os", &[])
        });
        let table = flags::target("x86_64-graphyx").unwrap();
        assert_eq!(
            flag_lines(table, "libx", &compiles),
            [
                "libx x86_64-graphyx * -ffreestanding -fno-builtin -O2 -mno-red-zone",
                "libx x86_64-graphyx hot.c -ffreestanding -fno-builtin -O3 -mno-red-zone",
                "libx x86_64-graphyx a.c@v1 -ffreestanding -fno-builtin -O2 -mno-red-zone -g",
            ]
        );
        assert!(flag_lines(table, "absent", &compiles).is_empty());
    }

    fn tree(specs: &[(&str, &str, &[&str])]) -> BTreeMap<String, manifest::Manifest> {
        let mut manifests = BTreeMap::new();
        for (name, targets, deps) in specs {
            let deps: Vec<String> = deps.iter().map(|d| format!("\"{d}\"")).collect();
            let text = format!(
                "name = \"{name}\"\nlayer = \"foundation\"\nlicense = \"BSD-2-Clause\"\n\
                 state = \"working\"\nkind = \"dylib\"\nsources = []\ntargets = [{targets}]\n\
                 deps.internal = [{}]\n",
                deps.join(", ")
            );
            let m = manifest::parse(&text).expect("fixture manifest parses");
            manifests.insert(m.name.clone(), m);
        }
        manifests
    }

    /// `forge shell` carries the per-dep sysroot `-I` and `-L` of the build.
    #[test]
    fn shell_env_searches_the_declared_deps_in_the_sysroot() {
        let mut m = tree(&[("base", "", &[]), ("user", "", &["base"])]);
        m.get_mut("base").unwrap().exports.headers = vec![String::from("include/*.h")];
        let x86 = flags::target("x86_64-graphyx").unwrap();
        let build = std::path::Path::new("/b/x86_64-graphyx");
        let env: BTreeMap<_, _> = shell_env(&m, &m["user"], x86, build).into_iter().collect();
        assert!(
            env["CFLAGS"].ends_with(
                " -isysroot /b/x86_64-graphyx/sysroot -fblocks \
                 -I/b/x86_64-graphyx/sysroot/base/usr/include",
            ),
            "{}",
            env["CFLAGS"]
        );
        assert_eq!(env["LDFLAGS"], "-L/b/x86_64-graphyx/sysroot/base/usr/lib");
        // `forge shell` is where makedefs runs by hand, and MakeInc.cmd:358 shells
        // out to `sw_vers` for this variable only when it sees no origin.
        assert_eq!(env["HOST_OS_VERSION"], hostinfo::values().product_version);
    }

    /// `forge sdk` merges what the build staged, each at the path its
    /// dependents saw, and refuses two components on one path.
    #[test]
    fn sdk_merges_the_staged_parts() {
        let root = std::env::temp_dir().join(format!("forge-sdk-{}", std::process::id()));
        let build = root.join("build");
        let sysroot = build.join("x86_64-graphyx/sysroot");
        for (rel, body) in [
            ("libdispatch/usr/include/dispatch/d.h", "d"),
            ("libdispatch/usr/lib/libdispatch.dylib", "lib"),
            ("xnu/usr/include/sys/x.h", "x"),
            ("xnu/System/Library/Frameworks/K.framework/Headers/k.h", "k"),
        ] {
            let path = sysroot.join(rel);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(&path, body).unwrap();
        }
        let mut m = tree(&[("libdispatch", "", &[]), ("xnu", "", &[])]);
        m.get_mut("libdispatch").unwrap().exports.headers = vec![String::from("dispatch/**.h")];
        m.get_mut("xnu").unwrap().dir = std::path::PathBuf::from("Kernel/xnu");
        let merged = sdk_in(&build, &m, "x86_64-graphyx");
        let read = |rel: &str| std::fs::read_to_string(sysroot.join(rel)).ok();
        let found = (
            read("usr/include/dispatch/d.h"),
            read("usr/lib/libdispatch.dylib"),
            read("usr/include/sys/x.h"),
            read("System/Library/Frameworks/K.framework/Headers/k.h"),
        );
        std::fs::remove_file(sysroot.join("xnu/usr/include/sys/x.h")).unwrap();
        let rerun = sdk_in(&build, &m, "x86_64-graphyx");
        let dropped = !sysroot.join("usr/include/sys/x.h").exists();
        std::fs::write(sysroot.join("xnu/usr/include/sys/x.h"), "x").unwrap();
        std::fs::create_dir_all(sysroot.join("libdispatch/usr/include/sys")).unwrap();
        std::fs::write(sysroot.join("libdispatch/usr/include/sys/x.h"), "y").unwrap();
        let clash = sdk_in(&build, &m, "x86_64-graphyx");
        std::fs::write(sysroot.join("libdispatch/usr/include/sys/x.h"), "x").unwrap();
        let unrelated = sdk_in(&build, &m, "x86_64-graphyx");
        for name in ["libdispatch", "xnu"] {
            m.get_mut(name).unwrap().source_root = String::from("Kernel/shared");
        }
        let shared = sdk_in(&build, &m, "x86_64-graphyx");
        std::fs::write(sysroot.join("libdispatch/usr/include/sys/x.h"), "y").unwrap();
        let differs = sdk_in(&build, &m, "x86_64-graphyx");
        std::fs::remove_dir_all(&root).ok();
        shared.expect("components that build one source_root may stage one file");
        unrelated.expect_err("equal bytes from two source directories");
        differs.expect_err("different bytes from one source_root");
        merged.expect("merges");
        rerun.expect("merges again");
        assert!(
            dropped,
            "a header gone from the staged parts stayed in sysroot/usr"
        );
        assert_eq!(
            found,
            (
                Some("d".into()),
                Some("lib".into()),
                Some("x".into()),
                Some("k".into())
            )
        );
        let err = clash.expect_err("two parts stage usr/include/sys/x.h");
        assert!(
            err.contains("E-SCHEMA") && err.contains("usr/include/sys/x.h"),
            "{err}"
        );
    }

    /// The files of one part go into the directory that a link of another part
    /// names, and not beside it.
    #[test]
    fn sdk_follows_the_links_of_a_framework() {
        let links = BTreeMap::from([
            (
                String::from("F.framework/Headers"),
                "Versions/Current/Headers".into(),
            ),
            (String::from("F.framework/Versions/Current"), "A".into()),
            (String::from("loop"), "loop".into()),
            (String::from("out"), "../../else".into()),
        ]);
        for (path, whole) in [
            (
                "F.framework/Headers/f.h",
                "F.framework/Versions/A/Headers/f.h",
            ),
            ("F.framework/Headers", "F.framework/Headers"),
            ("F.framework/Versions/A/F", "F.framework/Versions/A/F"),
            ("G.framework/Headers/g.h", "G.framework/Headers/g.h"),
        ] {
            assert_eq!(through_links(path, &links).as_deref(), Ok(whole));
        }
        through_links("loop/x", &links).expect_err("a loop");
        through_links("out/x", &links).expect_err("a link out of the SDK");
    }

    /// `forge stage` rewrites a copy only when the bytes differ, which is what
    /// lets ninja's restat spare the dependents of an unchanged one.
    #[test]
    fn stage_leaves_an_unchanged_copy_alone() {
        let dir = std::env::temp_dir().join(format!("forge-stage-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (from, to) = (dir.join("from.h"), dir.join("to.h"));
        std::fs::write(&from, "a").unwrap();
        stage(&from, &to).unwrap();
        let old = std::time::SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1);
        std::fs::File::options()
            .write(true)
            .open(&to)
            .unwrap()
            .set_modified(old)
            .unwrap();
        stage(&from, &to).unwrap();
        let kept = std::fs::metadata(&to).unwrap().modified().unwrap();
        std::fs::write(&from, "b").unwrap();
        stage(&from, &to).unwrap();
        let copied = std::fs::read_to_string(&to).unwrap();
        std::fs::remove_dir_all(&dir).ok();
        assert_eq!(kept, old);
        assert_eq!(copied, "b");
    }

    /// The staged copy keeps the source's mode, and a symlink where the copy
    /// goes is replaced by the copy, never written through.
    #[test]
    fn stage_keeps_the_mode_and_replaces_a_symlink() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("forge-stage-mode-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (from, to, victim) = (dir.join("tool"), dir.join("staged"), dir.join("victim"));
        std::fs::write(&from, "new").unwrap();
        std::fs::set_permissions(&from, std::fs::Permissions::from_mode(0o755)).unwrap();
        std::fs::write(&victim, "keep").unwrap();
        std::os::unix::fs::symlink(&victim, &to).unwrap();
        stage(&from, &to).unwrap();
        let kind = std::fs::symlink_metadata(&to).unwrap().file_type();
        let mode = std::fs::metadata(&to).unwrap().permissions().mode() & 0o777;
        let victim_text = std::fs::read_to_string(&victim).unwrap();
        let copied = std::fs::read_to_string(&to).unwrap();
        std::fs::remove_dir_all(&dir).ok();
        assert!(kind.is_file(), "{kind:?}");
        assert_eq!(mode, 0o755);
        assert_eq!(victim_text, "keep");
        assert_eq!(copied, "new");
    }

    /// `forge stage` of a directory copies the tree and removes what the
    /// source no longer has, files and directories alike.
    #[test]
    fn stage_of_a_directory_mirrors_it() {
        let dir = std::env::temp_dir().join(format!("forge-stage-dir-{}", std::process::id()));
        let (from, to) = (dir.join("from"), dir.join("to"));
        std::fs::remove_dir_all(&dir).ok();
        std::fs::create_dir_all(from.join("a/b")).unwrap();
        std::fs::create_dir_all(to.join("a/b")).unwrap();
        std::fs::create_dir_all(to.join("stale")).unwrap();
        std::fs::write(from.join("a/b/t.0"), "one").unwrap();
        std::fs::write(to.join("stale/old.0"), "old").unwrap();
        std::fs::write(to.join("a/b/gone.0"), "gone").unwrap();
        stage(&from, &to).unwrap();
        let copied = std::fs::read_to_string(to.join("a/b/t.0")).unwrap();
        let stale_gone = !to.join("stale").exists();
        let file_gone = !to.join("a/b/gone.0").exists();
        std::fs::remove_dir_all(from.join("a/b")).unwrap();
        std::fs::write(from.join("a/new.1"), "new").unwrap();
        stage(&from, &to).unwrap();
        let added = std::fs::read_to_string(to.join("a/new.1")).unwrap();
        let removed = !to.join("a/b").exists();
        std::fs::remove_dir_all(&dir).ok();
        assert_eq!(copied, "one");
        assert!(
            stale_gone && file_gone,
            "stale entries stay: {stale_gone} {file_gone}"
        );
        assert_eq!(added, "new");
        assert!(removed, "removed directory stays");
    }

    /// A copy below its source is not copied into itself, `.scratch` is not
    /// entered, and a link back to a directory above ends there.
    #[test]
    fn stage_of_a_directory_enters_no_scratch_no_loop_and_not_its_copy() {
        let dir = std::env::temp_dir().join(format!("forge-stage-loop-{}", std::process::id()));
        let from = dir.join("from");
        let to = from.join("out/copy");
        std::fs::remove_dir_all(&dir).ok();
        std::fs::create_dir_all(from.join("a")).unwrap();
        std::fs::create_dir_all(from.join(".scratch/run")).unwrap();
        std::fs::write(from.join("a/t.0"), "one").unwrap();
        std::fs::write(from.join(".scratch/run/big.0"), "big").unwrap();
        std::os::unix::fs::symlink(&from, from.join("a/up")).unwrap();
        stage(&from, &to).unwrap();
        stage(&from, &to).unwrap();
        let copied = std::fs::read_to_string(to.join("a/t.0")).unwrap();
        let scratch = to.join(".scratch").exists();
        let itself = to.join("out/copy").exists();
        let looped = to.join("a/up").exists();
        std::fs::remove_dir_all(&dir).ok();
        assert_eq!(copied, "one");
        assert!(!scratch, ".scratch was copied");
        assert!(!itself, "the copy was copied into itself");
        assert!(!looped, "a link to a directory above was entered");
    }

    /// A name that was a file and is a directory now, or the reverse, is
    /// mirrored too, and a symlink in the copy is replaced, not followed.
    #[test]
    fn stage_of_a_directory_swaps_files_and_directories() {
        let dir = std::env::temp_dir().join(format!("forge-stage-swap-{}", std::process::id()));
        let (from, to, outside) = (dir.join("from"), dir.join("to"), dir.join("outside"));
        for d in [
            from.join("a"),
            from.join("l"),
            to.join("b"),
            outside.clone(),
        ] {
            std::fs::create_dir_all(d).unwrap();
        }
        std::fs::write(from.join("a/x"), "ax").unwrap();
        std::fs::write(from.join("b"), "b").unwrap();
        std::fs::write(to.join("a"), "was a file").unwrap();
        std::fs::write(to.join("b/x"), "was in a directory").unwrap();
        std::fs::write(outside.join("keep"), "keep").unwrap();
        std::os::unix::fs::symlink(&outside, to.join("l")).unwrap();
        let staged = stage(&from, &to);
        let a = std::fs::read_to_string(to.join("a/x")).ok();
        let b = std::fs::read_to_string(to.join("b")).ok();
        let kept = outside.join("keep").exists();
        let link = std::fs::symlink_metadata(to.join("l")).map(|m| m.is_dir());
        std::fs::remove_dir_all(&dir).ok();
        assert_eq!(staged, Ok(()));
        assert_eq!((a.as_deref(), b.as_deref()), (Some("ax"), Some("b")));
        assert!(kept, "staging deleted a file outside the copy");
        assert!(link.unwrap(), "the symlink stayed");
    }

    /// ninja sees only the mtime of the copy's top directory: a change below a
    /// subdirectory moves it, and a run that changes nothing does not.
    #[test]
    fn stage_of_a_directory_dates_the_copy_by_its_last_change() {
        let dir = std::env::temp_dir().join(format!("forge-stage-date-{}", std::process::id()));
        let (from, to) = (dir.join("from"), dir.join("to"));
        std::fs::create_dir_all(from.join("a/b")).unwrap();
        std::fs::write(from.join("a/b/t"), "one").unwrap();
        stage(&from, &to).unwrap();
        let old = std::time::SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1_000_000);
        // Whether staging `from` again moves the mtime of `to`.
        let moved = || {
            let top = std::fs::File::open(&to).unwrap();
            top.set_modified(old).unwrap();
            stage(&from, &to).unwrap();
            std::fs::metadata(&to).unwrap().modified().unwrap() != old
        };
        let unchanged = moved();
        std::fs::write(from.join("a/b/t"), "two").unwrap();
        let edited = moved();
        std::fs::write(from.join("a/b/u"), "new").unwrap();
        let added = moved();
        std::fs::remove_file(from.join("a/b/t")).unwrap();
        let removed = moved();
        std::fs::remove_dir_all(&dir).ok();
        assert_eq!(
            (unchanged, edited, added, removed),
            (false, true, true, true)
        );
    }

    /// `--reverse` names each component's dependents, and a name narrows the
    /// output to that component.
    #[test]
    fn graph_reverse_lists_dependents() {
        let m = tree(&[
            ("base", "", &[]),
            ("mid", "", &["base"]),
            ("top", "", &["base", "mid"]),
        ]);
        let deps = graph::resolve(&m).expect("graph resolves");
        assert_eq!(
            graph_lines(&m, &deps, true, &[]),
            vec!["base <- mid top", "mid <- top"]
        );
        assert_eq!(
            graph_lines(&m, &deps, true, &[String::from("mid")]),
            vec!["mid <- top"]
        );
        assert_eq!(
            graph_lines(&m, &deps, false, &[String::from("mid")]),
            vec!["mid (foundation) -> base"]
        );
    }

    /// S01 lists the licence allowlist among the graph checks: `forge graph`
    /// refuses a copyleft manifest licence as the build does.
    #[test]
    fn graph_refuses_a_prohibited_manifest_license() {
        let dir = std::env::temp_dir().join(format!("forge-graph-gpl-{}", std::process::id()));
        std::fs::create_dir_all(dir.join("apps/a")).unwrap();
        std::fs::write(
            dir.join("apps/a/manifest.toml"),
            "name = \"a\"\nlayer = \"apps\"\nlicense = \"GPL-3.0\"\nstate = \"working\"\n\
             kind = \"executable\"\nsources = []\n",
        )
        .unwrap();
        let flags = Flags {
            reverse: false,
            forbid: false,
            print_only: false,
            ninja_only: false,
        };
        let err = run(Cmd::Graph, &dir, &[], "x86_64-graphyx", &[], &flags).unwrap_err();
        assert!(
            err.contains("E-LICENSE: a: manifest license 'GPL-3.0' is prohibited"),
            "{err}"
        );
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn an_executable_without_its_entry_point_is_named() {
        let ld = "FAILED: hello/hello\nld64.lld -arch x86_64 hello/main.c.o -o hello/hello\n\
                  ld64.lld: error: undefined symbol: _main\n>>> referenced by the entry point\n";
        let err = named_link_failure(ld).expect("named");
        assert!(
            err.starts_with("error: E-ENTRY") && err.contains("_main"),
            "{err}"
        );
        let other = "ld64.lld: error: undefined symbol: _puts\n>>> referenced by main.c.o\n";
        assert_eq!(named_link_failure(other), None);
    }

    #[test]
    fn unnamed_build_skips_components_without_the_target() {
        let m = tree(&[
            ("both", "\"x86_64-graphyx\", \"riscv64-graphyx\"", &[]),
            ("x86only", "\"x86_64-graphyx\"", &[]),
            ("any", "", &[]),
        ]);
        let deps = graph::resolve(&m).expect("graph resolves");
        let order = select_for_target(&m, &deps, &[], "riscv64-graphyx").expect("selects");
        assert_eq!(order, vec!["any".to_string(), "both".to_string()]);
    }

    /// ADR-36: `forge build -t host` with no names must not start LLVM's recipe,
    /// which cannot run outside the stage0 image; a named recipe runs.
    #[test]
    fn unnamed_host_build_leaves_the_recipes_out() {
        let mut m = BTreeMap::new();
        for text in [
            "name = \"llvm\"\nlayer = \"build-toolchain\"\nlicense = \"Apache-2.0\"\nstate = \"working\"\n\
             kind = \"host-tool\"\nsources = []\nrecipe = \"Tools/toolchain/stage1.sh\"\n",
            "name = \"tool\"\nlayer = \"build-toolchain\"\nlicense = \"BSD-2-Clause\"\nstate = \"working\"\n\
             kind = \"host-tool\"\nsources = []\ncargo = \"Cargo.toml\"\n",
        ] {
            let parsed = manifest::parse(text).expect("fixture manifest parses");
            m.insert(parsed.name.clone(), parsed);
        }
        let deps = graph::resolve(&m).expect("graph resolves");
        let order = select_for_target(&m, &deps, &[], "host").expect("selects");
        assert_eq!(order, vec!["tool".to_string()]);
        let order = select_for_target(&m, &deps, &["llvm".to_string()], "host").expect("selects");
        assert_eq!(order, vec!["llvm".to_string()]);
    }

    #[test]
    fn named_component_or_dep_without_the_target_is_an_error() {
        let m = tree(&[
            ("lib", "\"x86_64-graphyx\"", &[]),
            ("app", "\"x86_64-graphyx\", \"riscv64-graphyx\"", &["lib"]),
        ]);
        let deps = graph::resolve(&m).expect("graph resolves");
        let err = select_for_target(&m, &deps, &["app".to_string()], "riscv64-graphyx")
            .expect_err("lib cannot build for riscv64");
        assert!(
            err.contains("lib does not support target riscv64-graphyx"),
            "{err}"
        );
        let order = select_for_target(&m, &deps, &["app".to_string()], "x86_64-graphyx")
            .expect("both support x86_64");
        assert_eq!(order, vec!["lib".to_string(), "app".to_string()]);
    }

    /// S01: `targets` is checked only for the components a command selects,
    /// and a build with no names selects them all.
    #[test]
    fn an_unknown_target_stops_only_a_build_that_selects_it() {
        let m = tree(&[
            ("lib", "\"x86_64-graphyx\"", &[]),
            ("app", "\"x86_64-graphyx\"", &["lib"]),
            ("other", "\"x86-64-graphyx\"", &[]),
        ]);
        let deps = graph::resolve(&m).expect("graph resolves");
        let err = select_for_target(&m, &deps, &[], "x86_64-graphyx")
            .expect_err("the whole tree selects other");
        assert!(
            err.contains("E-SCHEMA: other: unknown target 'x86-64-graphyx'"),
            "{err}"
        );
        let order = select_for_target(&m, &deps, &["app".to_string()], "x86_64-graphyx")
            .expect("other is not selected");
        assert_eq!(order, vec!["lib".to_string(), "app".to_string()]);
        let err = select_for_target(&m, &deps, &["other".to_string()], "x86_64-graphyx")
            .expect_err("other is selected");
        assert!(
            err.contains("E-SCHEMA: other: unknown target 'x86-64-graphyx'"),
            "{err}"
        );
    }

    #[test]
    fn an_unknown_flags_table_stops_only_a_build_that_selects_it() {
        let mut m = tree(&[("lib", "", &[]), ("other", "", &[])]);
        m.get_mut("other")
            .unwrap()
            .flags
            .insert(String::from("mips-graphyx"), manifest::Flags::default());
        let deps = graph::resolve(&m).expect("graph resolves");
        let order = select_for_target(&m, &deps, &["lib".to_string()], "x86_64-graphyx")
            .expect("other is not selected");
        assert_eq!(order, vec!["lib".to_string()]);
        let err = select_for_target(&m, &deps, &["other".to_string()], "x86_64-graphyx")
            .expect_err("other is selected");
        assert!(
            err.contains("E-SCHEMA: other: unknown target 'mips-graphyx' in flags"),
            "{err}"
        );
    }

    #[test]
    fn an_upward_link_needs_apple_ld64() {
        let mut m = tree(&[("lo", "", &[]), ("up", "", &["lo"])]);
        for (name, manifest) in m.iter_mut() {
            manifest.kind = String::from("dylib");
            manifest.source_root = String::from("Libraries");
            manifest.targets = vec![String::from("x86_64-graphyx")];
            let _ = name;
        }
        m.get_mut("lo").unwrap().deps.upward = vec![String::from("up")];
        let order = [String::from("lo"), String::from("up")];
        let x86 = flags::target("x86_64-graphyx").unwrap();
        let empty = std::ffi::OsStr::new("");
        let hit = needs_unbuilt_ld64(&m, &order, x86, empty).map(|m| m.name.as_str());
        assert_eq!(hit, Some("lo"));
        assert!(needs_unbuilt_ld64(&m, &order[1..], x86, empty).is_none());
        let host = flags::target("host").unwrap();
        assert!(needs_unbuilt_ld64(&m, &order, host, empty).is_none());
        assert!(x86.link_with("dylib", true).unwrap().starts_with("ld64 "));
        assert!(x86
            .link_with("dylib", false)
            .unwrap()
            .starts_with("ld64.lld "));
    }

    #[test]
    fn a_kext_without_ld64_is_not_built_yet() {
        let mut m = tree(&[("lib", "", &[])]);
        let kext = manifest::parse(
            "name = \"kx\"\nlayer = \"kernel\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"kext\"\nsources = []\n",
        )
        .expect("kext manifest parses");
        m.insert(kext.name.clone(), kext);
        let x86 = flags::target("x86_64-graphyx").unwrap();
        let order = [String::from("lib"), String::from("kx")];
        let empty = std::ffi::OsStr::new("");
        let hit = needs_unbuilt_ld64(&m, &order, x86, empty).map(|m| m.name.as_str());
        assert_eq!(hit, Some("kx"));
        assert!(needs_unbuilt_ld64(&m, &order[..1], x86, empty).is_none());

        let dir = std::env::temp_dir().join(format!("forge-ld64-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("ld64"), "").unwrap();
        assert!(needs_unbuilt_ld64(&m, &order, x86, dir.as_os_str()).is_none());
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn an_incomplete_kext_with_no_sources_is_not_held_for_ld64() {
        let mut m = tree(&[("lib", "", &[])]);
        let kext = manifest::parse(
            "name = \"kx\"\nlayer = \"kernel\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"incomplete\"\nkind = \"kext\"\nsources = []\n",
        )
        .expect("kext manifest parses");
        m.insert(kext.name.clone(), kext);
        let x86 = flags::target("x86_64-graphyx").unwrap();
        let order = [String::from("lib"), String::from("kx")];
        let empty = std::ffi::OsStr::new("");
        assert!(needs_unbuilt_ld64(&m, &order, x86, empty).is_none());
    }

    #[test]
    fn root_is_the_nearest_ancestor_with_a_manifest_graph() {
        let base = std::env::temp_dir().join(format!("forge-root-{}", std::process::id()));
        let deep = base
            .join("build")
            .join("x86_64-graphyx")
            .join("xnu")
            .join("src");
        std::fs::create_dir_all(base.join("Manifests/xnu")).unwrap();
        std::fs::create_dir_all(&deep).unwrap();
        std::fs::write(base.join("Manifests/xnu/manifest.toml"), "").unwrap();
        assert_eq!(tree_root(deep.clone()), base);

        // A fixture tree inside the checkout: its own `build/` stops the walk,
        // so it never answers with the enclosing tree's sysroot.
        let fixture = base.join("fixture");
        let staged = fixture.join("build").join("x86_64-graphyx").join("sysroot");
        std::fs::create_dir_all(&staged).unwrap();
        assert_eq!(tree_root(staged.clone()), fixture);

        // No manifest anywhere above it: the start directory stands, so a
        // mistaken call fails where the caller pointed instead of elsewhere.
        let orphan = std::env::temp_dir().join(format!("forge-orphan-{}", std::process::id()));
        std::fs::create_dir_all(&orphan).unwrap();
        assert_eq!(tree_root(orphan.clone()), orphan);
        std::fs::remove_dir_all(&base).ok();
        std::fs::remove_dir_all(&orphan).ok();
    }

    #[test]
    fn a_binary_named_xcrun_answers_as_xcrun() {
        assert!(invoked_as(std::path::Path::new("/usr/bin/xcrun"), "xcrun"));
        assert!(invoked_as(std::path::Path::new("xcrun"), "xcrun"));
        assert!(!invoked_as(std::path::Path::new("/usr/bin/forge"), "xcrun"));
        assert!(!invoked_as(
            std::path::Path::new("/usr/bin/xcrun-tool"),
            "xcrun"
        ));
    }

    #[test]
    fn the_shell_hands_makedefs_this_binary_as_xcrun() {
        let (key, value) = xcrun_env(std::path::Path::new("/usr/local/bin/forge"));
        assert_eq!(key, "XCRUN");
        assert_eq!(value, "/usr/local/bin/forge sdk");
    }

    #[test]
    fn a_fixture_tree_under_a_build_dir_is_judged_as_itself() {
        let checkout = std::env::temp_dir().join(format!("forge-tree-{}", std::process::id()));
        for rel in [
            "Manifests/xnu/manifest.toml",
            "build/forge-tests/negative.1/apps/a/manifest.toml",
        ] {
            let path = checkout.join(rel);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(&path, "").unwrap();
        }
        let fixture = checkout.join("build/forge-tests/negative.1");
        assert_eq!(tree_root(fixture.clone()), fixture);
        assert_eq!(
            tree_root(checkout.join("build/x86_64-graphyx/xnu/src")),
            checkout
        );
        std::fs::remove_dir_all(&checkout).unwrap();
    }

    #[test]
    fn a_tests_dir_holding_a_layer_is_not_taken_for_the_tree() {
        let checkout = std::env::temp_dir().join(format!("forge-tests-{}", std::process::id()));
        for rel in [
            "Manifests/xnu/manifest.toml",
            "Tests/apps/hello-cli/manifest.toml",
            "Tests/forge/codesign/run.sh",
        ] {
            let path = checkout.join(rel);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::write(&path, "").unwrap();
        }
        assert_eq!(
            tree_root(checkout.join("Tests/forge/codesign")),
            checkout,
            "`apps` is a layer, so only a path under a build tree may anchor on components"
        );
        std::fs::remove_dir_all(&checkout).unwrap();
    }
}
