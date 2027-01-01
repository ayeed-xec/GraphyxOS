// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge sdk --show-sdk-path` and friends: the toolchain locator XNU's makedefs
//! calls, answered natively from this tree instead of Apple's binary.
//! MakeInc.cmd asks exactly two kinds of question
//! (`Kernel/xnu/makedefs/MakeInc.cmd:127-252`): where the SDK is, and where a
//! tool is. Both are facts forge already owns — the staged sysroot
//! (`<build>/<target>/sysroot`) and the stage-1 bin — so this is a lookup, not an
//! emulation.
//!
//! The tree's makedefs patch (`Manifests/xnu/patches/xcrun-from-environment`) lets
//! `XCRUN` come from the environment, so `Kernel/make.sh` passes
//! `XCRUN="forge sdk -t <target>"`, and the vendored default `/usr/bin/xcrun`
//! still stands for anyone building the tree as Apple shipped it.
//!
//! An absent tool is exit 1, which is how makedefs says "this host does not
//! ship lipo/dsymutil" and drops the feature. An unknown query is exit 2: a
//! caller asking for something we do not model is a planning error, not an
//! absence.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

/// What makedefs asked for.
#[derive(Debug, PartialEq, Eq)]
pub enum Query {
    SdkPath,
    SdkVersion,
    SdkPlatformPath,
    Find(String),
}

/// The answers the caller supplies, so `answer` is pure and testable.
pub struct Context<'a> {
    pub sysroot: Option<&'a Path>,
    pub version: &'a str,
    pub path: Option<&'a OsString>,
}

/// Parse xcrun's argument list. `-verbose` and `-sdk <name>` only select what
/// to print, and makedefs passes them; the name itself is ignored because the
/// only SDK this tree has is its own staged one.
pub fn parse(args: &[String]) -> Result<Query, String> {
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "-verbose" | "--verbose" => i += 1,
            "-sdk" | "--sdk" => {
                if i + 1 >= args.len() {
                    return Err(String::from("error: xcrun: -sdk needs a name"));
                }
                i += 2;
            }
            "-show-sdk-path" | "--show-sdk-path" => return Ok(Query::SdkPath),
            "-show-sdk-version" | "--show-sdk-version" | "-show-sdk-build-version" => {
                return Ok(Query::SdkVersion)
            }
            "-show-sdk-platform-path" | "--show-sdk-platform-path" => {
                return Ok(Query::SdkPlatformPath)
            }
            "-find" | "--find" => {
                return match args.get(i + 1) {
                    Some(tool) => Ok(Query::Find(tool.clone())),
                    None => Err(String::from("error: xcrun: -find needs a tool name")),
                }
            }
            other => {
                return Err(format!(
                    "error: xcrun: unsupported query '{other}'; forge answers \
                     -show-sdk-path, -show-sdk-version, -show-sdk-platform-path \
                     and -find <tool>"
                ))
            }
        }
    }
    Err(String::from("error: xcrun: no query given"))
}

/// xnu's makedefs ask for `bison` to run its parsers. bison and yacc are GPL
/// programs (ADR-48), so the answer is always byacc, which parses the same
/// grammars and marks its output `YYBYACC`; when byacc is absent the answer is
/// absent too, never a GPL bison that happens to be on the host.
fn tool_name(tool: &str) -> &str {
    match tool {
        "bison" | "yacc" => "byacc",
        other => other,
    }
}

/// One tool by name: every PATH entry in order, so the answer agrees with
/// what a build actually runs.
fn find(path: Option<&OsString>, tool: &str) -> Option<PathBuf> {
    let tool = tool_name(tool);
    std::env::split_paths(path?)
        .map(|dir| dir.join(tool))
        .find(|candidate| candidate.is_file())
}

/// The answer for `query`, or the message to print on the error stream.
pub fn answer(query: &Query, ctx: &Context) -> Result<String, String> {
    match query {
        Query::SdkPath => match ctx.sysroot {
            Some(root) => Ok(root.display().to_string()),
            None => Err(String::from(
                "error: xcrun: no sysroot is staged for this target; run forge sdk first",
            )),
        },
        Query::SdkVersion => Ok(ctx.version.to_string()),
        Query::SdkPlatformPath => match ctx.sysroot {
            Some(root) => Ok(root.parent().unwrap_or(root).display().to_string()),
            None => Err(String::from(
                "error: xcrun: no sysroot is staged for this target; run forge sdk first",
            )),
        },
        Query::Find(tool) => match find(ctx.path, tool) {
            Some(found) => Ok(found.display().to_string()),
            // Empty, not an error message: makedefs reads exit 1 as "absent".
            None => Err(String::new()),
        },
    }
}

/// `forge sdk [-t <target>] <query>`: the four queries makedefs asks, or a tool
/// name to run. An absent tool exits 1 and prints nothing, which is how
/// makedefs says "this host does not ship lipo/dsymutil".
pub fn sdk_front_end(tree: &Path, target: &str, args: &[String]) -> Result<(), String> {
    let mut rest = args.iter();
    let mut target = target.to_string();
    let mut query_args: Vec<String> = Vec::new();
    while let Some(arg) = rest.next() {
        if arg == "-t" {
            target = match rest.next() {
                Some(t) => t.clone(),
                None => return Err(String::from("error: sdk: -t needs a target")),
            };
            continue;
        }
        query_args.push(arg.clone());
    }
    if crate::flags::target(&target).is_none() {
        return Err(format!(
            "error: E-SCHEMA: unknown target '{target}' (S01 target table)"
        ));
    }

    // `forge sdk clang --version` runs the tool, the way `xcrun clang` does.
    if let Some(first) = query_args.first() {
        if !first.starts_with('-') {
            let status = std::process::Command::new(first)
                .args(&query_args[1..])
                .status()
                .map_err(|e| format!("error: sdk: run {first}: {e}"))?;
            std::process::exit(status.code().unwrap_or(1));
        }
    }

    let sysroot = crate::build_root(tree)
        .join(&target)
        .join(crate::flags::SYSROOT);
    let version = std::env::var("SDK_VERSION").unwrap_or_else(|_| String::from("0.1"));
    let path = std::env::var_os("PATH");
    let ctx = Context {
        sysroot: Some(sysroot.as_path()).filter(|p| p.is_dir()),
        version: &version,
        path: path.as_ref(),
    };

    let query = parse(&query_args)?;
    match answer(&query, &ctx) {
        Ok(text) => {
            println!("{text}");
            Ok(())
        }
        Err(text) if text.is_empty() => {
            // -find found nothing: exit 1, printing nothing.
            std::process::exit(1);
        }
        Err(text) => Err(text),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ctx<'a>(sysroot: Option<&'a Path>, path: Option<&'a OsString>) -> Context<'a> {
        Context {
            sysroot,
            version: "14.0",
            path,
        }
    }

    fn args(list: &[&str]) -> Vec<String> {
        list.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn every_query_makedefs_makes_is_understood() {
        // Read from the vendored MakeInc.cmd so a new upstream query fails
        // here rather than halfway through a build.
        let tree = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let text = std::fs::read_to_string(tree.join("Kernel/xnu/makedefs/MakeInc.cmd"))
            .expect("the vendored MakeInc.cmd");
        let mut seen = 0;
        for call in text.split("$(XCRUN)").skip(1) {
            // The first line of the remainder holds the verb; a nested
            // `$(SDKROOT)` would otherwise truncate at its own `)`.
            let line = call.lines().next().unwrap_or("");
            let verb = line
                .split_whitespace()
                .find(|w| w.starts_with("-show-sdk") || *w == "-find")
                .unwrap_or("")
                // The call ends with the make `)`; the verb is what is left.
                .trim_end_matches(')');
            seen += 1;
            let probe = match verb {
                "-show-sdk-path" => args(&["-sdk", "macosx", "-show-sdk-path"]),
                "-show-sdk-version" => args(&["-show-sdk-version"]),
                "-show-sdk-platform-path" => args(&["-show-sdk-platform-path"]),
                "-find" => args(&["-find", "clang"]),
                other => panic!("unhandled xcrun query in MakeInc.cmd: {other:?}"),
            };
            assert!(parse(&probe).is_ok(), "{probe:?} must parse");
        }
        assert!(seen > 0, "MakeInc.cmd no longer calls $(XCRUN)?");
    }

    #[test]
    fn verbose_and_sdk_prefixes_are_tolerated() {
        assert_eq!(
            parse(&args(&["-verbose", "-sdk", "macosx", "-show-sdk-path"])),
            Ok(Query::SdkPath)
        );
    }

    #[test]
    fn an_unknown_query_is_an_error_not_an_absence() {
        let err = parse(&args(&["-frobnicate"])).unwrap_err();
        assert!(err.contains("unsupported query"), "{err}");
    }

    #[test]
    fn the_sdk_path_is_the_staged_sysroot() {
        let root = Path::new("/t/build/x86_64-graphyx/sysroot");
        let c = ctx(Some(root), None);
        assert_eq!(
            answer(&Query::SdkPath, &c).unwrap(),
            "/t/build/x86_64-graphyx/sysroot"
        );
        assert_eq!(
            answer(&Query::SdkPlatformPath, &c).unwrap(),
            "/t/build/x86_64-graphyx"
        );
    }

    #[test]
    fn an_unstaged_sysroot_says_so() {
        let c = ctx(None, None);
        let err = answer(&Query::SdkPath, &c).unwrap_err();
        assert!(err.contains("run forge sdk"), "{err}");
    }

    #[test]
    fn find_answers_with_the_first_match_and_says_nothing_when_absent() {
        let dir = std::env::temp_dir().join(format!("forge-xcrun-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("clang"), b"").unwrap();
        let path = dir.clone().into_os_string();
        let c = ctx(None, Some(&path));
        assert_eq!(
            answer(&Query::Find(String::from("clang")), &c).unwrap(),
            dir.join("clang").display().to_string()
        );
        assert_eq!(
            answer(&Query::Find(String::from("lipo")), &c),
            Err(String::new()),
            "absent must be empty, so the caller exits 1"
        );
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn bison_and_yacc_resolve_to_byacc_and_never_to_a_gpl_parser() {
        let dir = std::env::temp_dir().join(format!("forge-xcrun-byacc-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("byacc"), b"").unwrap();
        std::fs::write(dir.join("bison"), b"").unwrap();
        let path = dir.clone().into_os_string();
        let c = ctx(None, Some(&path));
        for asked in ["bison", "yacc"] {
            assert_eq!(
                answer(&Query::Find(String::from(asked)), &c).unwrap(),
                dir.join("byacc").display().to_string(),
                "{asked} must be answered by byacc, not by the bison beside it"
            );
        }
        std::fs::remove_file(dir.join("byacc")).unwrap();
        assert_eq!(
            answer(&Query::Find(String::from("bison")), &c),
            Err(String::new()),
            "with no byacc the answer is absent, never the GPL bison"
        );
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn the_version_is_whatever_the_caller_declared() {
        let c = ctx(None, None);
        assert_eq!(answer(&Query::SdkVersion, &c).unwrap(), "14.0");
    }
}
