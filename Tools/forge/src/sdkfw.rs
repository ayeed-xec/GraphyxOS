// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The second half of `forge sdk`: a merged `usr/` tree is a sysroot, but an
//! Apple SDK presents every exported library as a framework bundle under
//! `System/Library/Frameworks/`, with `Versions/A`, a module map and an
//! Info.plist. These functions build that presentation from the merged tree;
//! they never move what `usr/` holds, so a sysroot consumer and a framework
//! consumer read the same bytes.
//!
//! SDKSettings.json names the macOS platform (ADR-02, ADR-840): `PlatformName`
//! and `CanonicalName` are what compilers and build systems look up, so they
//! read as a macOS SDK's do. `DisplayName` says who made the SDK, so it is ours.

use crate::manifest::Manifest;
use std::collections::BTreeMap;
use std::path::Path;

pub(crate) const GENERATION: &str = "26.5";

/// Writes `SDKSettings.json`, the file `clang -isysroot` and a developer's
/// `xcrun --show-sdk-path` habit both read.
pub fn write_sdk_settings(sysroot: &Path) -> Result<(), String> {
    let body = format!(
        concat!(
            "{{\n",
            "  \"CanonicalName\": \"macosx{gen}\",\n",
            "  \"Version\": \"{gen}\",\n",
            "  \"DisplayName\": \"GRAPHYX {gen}\",\n",
            "  \"PlatformName\": \"macosx\",\n",
            "  \"DefaultDeploymentTarget\": \"{gen}\",\n",
            "  \"MaximumDeploymentTarget\": \"{gen}.99\",\n",
            "  \"MinimalDisplayName\": \"GRAPHYX {gen}\"\n",
            "}}\n"
        ),
        gen = GENERATION
    );
    write(&sysroot.join("SDKSettings.json"), &body)
}

/// Writes `usr/lib/libSystem.tbd`, the text stub the linker resolves
/// `-lSystem` against. The symbol list is read from the staged seam header,
/// not typed here, so the stub and the seam cannot drift apart: a function
/// the seam stops declaring leaves the stub in the same edit. A sysroot with
/// no staged seam gets no stub — there is nothing for it to resolve.
pub fn write_libsystem_tbd(sysroot: &Path) -> Result<usize, String> {
    let header = sysroot.join("usr/include/System/surface.h");
    let Ok(text) = std::fs::read_to_string(&header) else {
        return Ok(0);
    };
    let symbols = seam_symbols(&text);
    if symbols.is_empty() {
        return Err(format!(
            "error: {} declares no functions; an empty libSystem stub would hide every seam gap",
            header.display()
        ));
    }
    let targets = "[ x86_64-graphyx, arm64-graphyx, riscv64-graphyx ]";
    let list = symbols
        .iter()
        .map(|s| format!("_{s}"))
        .collect::<Vec<_>>()
        .join(", ");
    let body = format!(
        "--- !tapi-tbd\ntbd-version: 4\ntargets: {targets}\n\
         install-name: /usr/lib/libSystem.B.dylib\ncurrent-version: 1\n\
         exports:\n  - targets: {targets}\n    symbols: [ {list} ]\n...\n"
    );
    let lib = sysroot.join("usr/lib");
    std::fs::create_dir_all(&lib).map_err(|e| format!("error: create {}: {e}", lib.display()))?;
    write(&lib.join("libSystem.tbd"), &body)?;
    Ok(symbols.len())
}

/// Function names a header declares at the start of a line. The seam lists one
/// prototype per line, which is the property this relies on; `write_libsystem_tbd`
/// fails loudly rather than emit an empty stub when that stops being true.
fn seam_symbols(text: &str) -> Vec<String> {
    let mut out = Vec::new();
    for line in text.lines() {
        if line.starts_with(char::is_whitespace) || line.starts_with('#') || line.starts_with("/*")
        {
            continue;
        }
        let Some(open) = line.find('(') else { continue };
        let head = &line[..open];
        let name: String = head
            .chars()
            .rev()
            .take_while(|c| c.is_ascii_alphanumeric() || *c == '_')
            .collect::<Vec<_>>()
            .into_iter()
            .rev()
            .collect();
        let returns = &head[..head.len().saturating_sub(name.len())];
        // `void free(...)`: the separator is a space that a trim would eat,
        // `void *memcpy(...)`: an asterisk. Both are declarations; a bare
        // `name(...)` at line start is not.
        if name.is_empty() || !returns.ends_with([' ', '*']) || returns.trim().is_empty() {
            continue;
        }
        if !out.contains(&name) {
            out.push(name);
        }
    }
    out
}

/// Emits one `System/Library/Frameworks/<Name>.framework` per dylib component
/// that stages headers under `usr/include/<Name>/`. Returns the bundle names,
/// in manifest order, for the summary line.
pub fn framework_bundles(
    sysroot: &Path,
    manifests: &BTreeMap<String, Manifest>,
) -> Result<Vec<String>, String> {
    let mut emitted = Vec::new();
    for m in manifests.values() {
        if m.kind != "dylib" {
            continue;
        }
        let inc = sysroot.join("usr/include").join(&m.name);
        if !inc.is_dir() {
            continue;
        }
        bundle(sysroot, m)?;
        emitted.push(m.name.clone());
    }
    Ok(emitted)
}

fn bundle(sysroot: &Path, m: &Manifest) -> Result<(), String> {
    let fw = sysroot
        .join("System/Library/Frameworks")
        .join(format!("{}.framework", m.name));
    let versions = fw.join("Versions/A");
    copy_tree(
        &sysroot.join("usr/include").join(&m.name),
        &versions.join("Headers"),
    )?;
    write(&versions.join("Modules/module.modulemap"), &module_map(m))?;
    write(&versions.join("Resources/Info.plist"), &info_plist(m))?;
    for lib in &m.exports.libs {
        if !lib.ends_with(".dylib") {
            continue;
        }
        let src = sysroot.join("usr/lib").join(lib);
        if src.is_file() {
            // Apple names a framework's binary after the framework, without
            // the extension, so the root `AppKit -> Versions/Current/AppKit`
            // symlink resolves to a file the linker and dyld can open.
            let leaf = lib.trim_end_matches(".dylib");
            let dst = versions.join(leaf);
            std::fs::copy(&src, &dst)
                .map_err(|e| format!("error: install {}: {e}", src.display()))?;
        }
    }
    symlink("A", &fw.join("Versions/Current"))?;
    for rel in [
        m.name.to_string(),
        String::from("Headers"),
        String::from("Modules"),
        String::from("Resources"),
    ] {
        symlink(&format!("Versions/Current/{rel}"), &fw.join(&rel))?;
    }
    Ok(())
}

/// A framework module so `import AppKit` works from Swift and from clang's
/// modules, with the umbrella header every component ships.
fn module_map(m: &Manifest) -> String {
    format!(
        concat!(
            "framework module {name} {{\n",
            "  umbrella header \"{name}.h\"\n",
            "\n",
            "  export *\n",
            "  module * {{ export * }}\n",
            "}}\n"
        ),
        name = m.name
    )
}

fn info_plist(m: &Manifest) -> String {
    format!(
        concat!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n",
            "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" ",
            "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n",
            "<plist version=\"1.0\">\n",
            "<dict>\n",
            "\t<key>CFBundleDevelopmentRegion</key><string>English</string>\n",
            "\t<key>CFBundleExecutable</key><string>{name}</string>\n",
            "\t<key>CFBundleIdentifier</key><string>org.graphyx.{name}</string>\n",
            "\t<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>\n",
            "\t<key>CFBundleName</key><string>{name}</string>\n",
            "\t<key>CFBundlePackageType</key><string>FMWK</string>\n",
            "\t<key>CFBundleShortVersionString</key><string>{gen}</string>\n",
            "\t<key>CFBundleVersion</key><string>{gen}</string>\n",
            "</dict>\n",
            "</plist>\n"
        ),
        name = m.name,
        gen = GENERATION
    )
}

fn copy_tree(src: &Path, dst: &Path) -> Result<(), String> {
    let entries =
        std::fs::read_dir(src).map_err(|e| format!("error: read {}: {e}", src.display()))?;
    for entry in entries.flatten() {
        let path = entry.path();
        if path.is_dir() {
            copy_tree(&path, &dst.join(entry.file_name()))?;
            continue;
        }
        if let Some(parent) = dst.join(entry.file_name()).parent() {
            std::fs::create_dir_all(parent)
                .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
        }
        std::fs::copy(&path, dst.join(entry.file_name()))
            .map_err(|e| format!("error: install {}: {e}", path.display()))?;
    }
    Ok(())
}

fn symlink(target: &str, link: &Path) -> Result<(), String> {
    if link.symlink_metadata().is_ok() {
        return Ok(());
    }
    std::os::unix::fs::symlink(target, link)
        .map_err(|e| format!("error: link {} -> {}: {e}", link.display(), target))
}

pub(crate) fn write(path: &Path, body: &str) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|e| format!("error: create {}: {e}", parent.display()))?;
    }
    std::fs::write(path, body).map_err(|e| format!("error: write {}: {e}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dylib_manifest(name: &str) -> Manifest {
        let text = format!(
            "name = \"{name}\"\nlayer = \"frameworks\"\nlicense = \"BSD-2-Clause\"\n\
             state = \"working\"\nkind = \"dylib\"\nsources = []\ntargets = [\"host\"]\n\
             deps.internal = []\n[exports]\nheaders = [\"{name}/**.h\"]\n\
             libs    = [\"{name}.dylib\"]\n"
        );
        crate::manifest::parse(&text).expect("fixture manifest parses")
    }

    /// The bundle an Apple-shaped SDK presents: versioned, symlinked, with a
    /// module map that names the framework and an identity that is ours.
    #[test]
    fn a_dylib_with_headers_gets_a_framework_bundle() {
        let root = std::env::temp_dir().join(format!("forge-sdkfw-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let sysroot = root.join("sysroot");
        write(&sysroot.join("usr/include/AppKit/AppKit.h"), "@appkit\n").unwrap();
        write(&sysroot.join("usr/lib/AppKit.dylib"), "lib").unwrap();

        let mut manifests = BTreeMap::new();
        // A component without staged headers must not produce a bundle.
        manifests.insert(String::from("libSystem"), dylib_manifest("libSystem"));
        let mut appkit = dylib_manifest("AppKit");
        appkit.exports.libs = vec![String::from("AppKit.dylib")];
        manifests.insert(String::from("AppKit"), appkit);

        let out = framework_bundles(&sysroot, &manifests).unwrap();
        assert_eq!(out, vec![String::from("AppKit")]);

        let fw = sysroot.join("System/Library/Frameworks/AppKit.framework");
        assert_eq!(
            std::fs::read_to_string(fw.join("Headers/AppKit.h")).unwrap(),
            "@appkit\n"
        );
        assert_eq!(
            std::fs::read_to_string(fw.join("Versions/A/Headers/AppKit.h")).unwrap(),
            "@appkit\n"
        );
        let map = std::fs::read_to_string(fw.join("Modules/module.modulemap")).unwrap();
        assert!(map.contains("framework module AppKit"), "{map}");
        assert!(map.contains("umbrella header \"AppKit.h\""), "{map}");
        let plist = std::fs::read_to_string(fw.join("Resources/Info.plist")).unwrap();
        assert!(plist.contains("<string>FMWK</string>"), "{plist}");
        assert!(plist.contains("org.graphyx.AppKit"), "{plist}");
        assert!(
            fw.join("Versions/A/AppKit").is_file(),
            "the binary is named after the framework, without the extension"
        );
        assert!(
            fw.join("AppKit").is_file(),
            "the root binary symlink must resolve, not dangle"
        );
        assert!(fw.join("AppKit").symlink_metadata().is_ok());
        assert!(fw.join("Versions/Current").symlink_metadata().is_ok());

        write_sdk_settings(&sysroot).unwrap();
        let settings = std::fs::read_to_string(sysroot.join("SDKSettings.json")).unwrap();
        for line in [
            "\"CanonicalName\": \"macosx26.5\"",
            "\"PlatformName\": \"macosx\"",
            "\"DisplayName\": \"GRAPHYX 26.5\"",
            "\"MinimalDisplayName\": \"GRAPHYX 26.5\"",
        ] {
            assert!(settings.contains(line), "{line} is not in {settings}");
        }
        assert!(!settings.contains("graphyx"), "{settings}");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn the_stub_lists_every_function_the_seam_declares() {
        let tree = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let seam = tree.join("Manifests/libSystem/include/System/surface.h");
        let text = std::fs::read_to_string(&seam).unwrap();
        let symbols = seam_symbols(&text);
        // The header's own count of prototypes is the expectation, so adding a
        // seam function extends this test with it instead of failing it.
        let declarations = text
            .lines()
            .filter(|l| !l.starts_with(char::is_whitespace))
            .filter(|l| l.contains('(') && l.trim_end().ends_with(';'))
            .filter(|l| !l.starts_with('#'))
            .count();
        assert_eq!(symbols.len(), declarations, "{symbols:?}");
        for want in ["malloc", "free", "strlen", "fabs", "sin"] {
            assert!(
                symbols.iter().any(|s| s == want),
                "{want} missing from {symbols:?}"
            );
        }

        let root = std::env::temp_dir().join(format!("forge-seam-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let sysroot = root.join("sysroot");
        // The stub reads the seam from the sysroot it serves, so a sysroot
        // with no staged seam gets no stub at all: there is nothing for it to
        // resolve, and an empty stub would hide every missing symbol.
        let empty = sysroot.join("empty");
        std::fs::create_dir_all(&empty).unwrap();
        assert_eq!(write_libsystem_tbd(&empty).unwrap(), 0);
        assert!(!empty.join("usr/lib/libSystem.tbd").exists());
        let staged = sysroot.join("usr/include/System");
        std::fs::create_dir_all(&staged).unwrap();
        std::fs::write(staged.join("surface.h"), &text).unwrap();
        let n = write_libsystem_tbd(&sysroot).unwrap();
        assert_eq!(n, symbols.len());
        let tbd = std::fs::read_to_string(sysroot.join("usr/lib/libSystem.tbd")).unwrap();
        assert!(tbd.starts_with("--- !tapi-tbd"), "{tbd}");
        assert!(tbd.contains("_malloc"), "{tbd}");
        assert!(
            !tbd.contains("macosx"),
            "the stub must not claim Apple's platform: {tbd}"
        );
        let _ = std::fs::remove_dir_all(&root);
    }
}
