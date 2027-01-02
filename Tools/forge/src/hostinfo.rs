// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge hostinfo`: the `sw_vers` answers XNU's makedefs asks for, read from forge's
//! own constants instead of Apple's binary.
//!
//! MakeInc.cmd assigns `HOST_OS_VERSION` from `sw_vers -productVersion`
//! (`Kernel/xnu/makedefs/MakeInc.cmd:358-359`), and the host build uses it as
//! `-mmacosx-version-min` (`Kernel/xnu/SETUP/config/Makefile:12`). The other
//! questions `sw_vers` answers — product name and build version — are asked by
//! the tree's probes and tests (`Tests/probes/run.sh:113,151-152`,
//! `Kernel/xnu/tools/tests/execperf/test.sh:9`).
//!
//! The values are the ADR-01 target generation, the same ones an image has
//! in `SystemVersion.plist` (`system_version.rs`): macOS 26.5, build 25F71.
//!
//! A build that needs a different host generation can override each answer
//! with `HOST_PRODUCT_NAME`, `HOST_PRODUCT_VERSION` or
//! `HOST_BUILD_VERSION`; forge never runs a shell or another host tool.

use std::path::Path;

/// The product name applications compare against (SYSTEM-DESIGN.md, "Branding
/// decision"): user-visible branding is GRAPHYX, but the values APIs return
/// stay macOS-compatible.
pub const PRODUCT_NAME: &str = "macOS";

/// ADR-162: the user-space ABI target, the version forge stamps into binaries.
const PRODUCT_VERSION: &str = crate::flags::DEPLOYMENT;

/// ADR-162: the build number of that version, as Apple's release page has it. The
/// two change together.
pub const BUILD_VERSION: &str = "25F71";

/// What the caller asked for; `sw_vers` with no flag prints all three.
#[derive(Debug, PartialEq, Eq)]
pub enum Query {
    ProductName,
    ProductVersion,
    BuildVersion,
    All,
}

/// The answers the caller supplies, so `answer` is pure and testable.
pub struct Context<'a> {
    pub product_name: &'a str,
    pub product_version: &'a str,
    pub build_version: &'a str,
}

/// Parse sw_vers' argument list. The flags are the three makedefs and the
/// tree's scripts use; no flag means print them all. An unknown flag is a
/// caller mistake, not a query we silently ignore.
pub fn parse(args: &[String]) -> Result<Query, String> {
    let mut query = Query::All;
    for arg in args {
        query = match arg.as_str() {
            "-productName" | "--productName" => Query::ProductName,
            "-productVersion" | "--productVersion" => Query::ProductVersion,
            "-buildVersion" | "--buildVersion" => Query::BuildVersion,
            other => {
                return Err(format!(
                    "error: sw_vers: unsupported query '{other}'; forge answers \
                     -productName, -productVersion and -buildVersion"
                ))
            }
        };
    }
    Ok(query)
}

/// The answer for `query`, or the message to print on the error stream.
pub fn answer(query: &Query, ctx: &Context) -> Result<String, String> {
    match query {
        Query::ProductName => Ok(ctx.product_name.to_string()),
        Query::ProductVersion => Ok(ctx.product_version.to_string()),
        Query::BuildVersion => Ok(ctx.build_version.to_string()),
        Query::All => Ok(format!(
            "ProductName:\t{}\nProductVersion:\t{}\nBuildVersion:\t{}",
            ctx.product_name, ctx.product_version, ctx.build_version
        )),
    }
}

/// The values this process answers with: the ADR-01 constants, unless the
/// environment overrode them.
pub struct Values {
    pub product_name: String,
    pub product_version: String,
    pub build_version: String,
}

fn from_env(name: &str, default: &str) -> String {
    std::env::var(name).unwrap_or_else(|_| default.to_string())
}

/// Read the answers once, so a caller that both prints and exports them cannot
/// see two different values.
pub fn values() -> Values {
    Values {
        product_name: from_env("HOST_PRODUCT_NAME", PRODUCT_NAME),
        product_version: from_env("HOST_PRODUCT_VERSION", PRODUCT_VERSION),
        build_version: from_env("HOST_BUILD_VERSION", BUILD_VERSION),
    }
}

/// The environment that stops makedefs calling `sw_vers` at all.
///
/// `MakeInc.cmd:358-359` assigns `HOST_OS_VERSION` from
/// `$(shell sw_vers -productVersion)` only *inside*
/// `ifeq ($(origin HOST_OS_VERSION),undefined)`, so exporting the variable
/// makes that line unreachable. That is why this needs no entry under
/// `Manifests/xnu/patches`: the guard is XNU's own, not something we added.
pub fn environment() -> Vec<(&'static str, String)> {
    vec![("HOST_OS_VERSION", values().product_version)]
}

/// `forge hostinfo [-productName|-productVersion|-buildVersion]`: the answers
/// `sw_vers` would give, for a person or a script. The build does not call
/// this front end — [`environment`] is what keeps makedefs off `sw_vers` — and
/// the tree is unused, which keeps the signature stable if an answer ever
/// needs to come from it.
pub fn run(_tree: &Path, args: &[String]) -> Result<(), String> {
    let values = values();
    let ctx = Context {
        product_name: &values.product_name,
        product_version: &values.product_version,
        build_version: &values.build_version,
    };

    let query = parse(args)?;
    println!("{}", answer(&query, &ctx)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(list: &[&str]) -> Vec<String> {
        list.iter().map(|s| s.to_string()).collect()
    }

    fn ctx() -> Context<'static> {
        Context {
            product_name: "macOS",
            product_version: "26.5",
            build_version: "25F71",
        }
    }

    #[test]
    fn the_product_name_is_the_compatible_one() {
        assert_eq!(
            answer(&Query::ProductName, &ctx()).unwrap(),
            "macOS".to_string()
        );
    }

    #[test]
    fn the_product_version_is_the_adr_01_generation() {
        assert_eq!(
            answer(&Query::ProductVersion, &ctx()).unwrap(),
            "26.5".to_string()
        );
    }

    #[test]
    fn the_build_version_is_the_adr_01_build() {
        assert_eq!(
            answer(&Query::BuildVersion, &ctx()).unwrap(),
            "25F71".to_string()
        );
    }

    #[test]
    fn no_flag_prints_all_three() {
        assert_eq!(
            answer(&Query::All, &ctx()).unwrap(),
            "ProductName:\tmacOS\nProductVersion:\t26.5\nBuildVersion:\t25F71"
        );
    }

    #[test]
    fn every_sw_vers_query_in_makedefs_is_understood() {
        // Read from the vendored makedefs so a new upstream query fails here
        // rather than halfway through a build.
        let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Kernel/xnu/makedefs");
        let mut seen = 0;
        for entry in std::fs::read_dir(&dir).expect("the vendored makedefs directory") {
            let path = entry.expect("a makedefs entry").path();
            if !path.is_file() {
                continue;
            }
            let text = std::fs::read_to_string(&path).unwrap_or_default();
            for call in text.split("sw_vers").skip(1) {
                let tail = call.lines().next().unwrap_or("").trim_start();
                let flag = tail
                    .split_whitespace()
                    .next()
                    .unwrap_or("")
                    // The call ends with the make `)`; the flag is what is left.
                    .trim_end_matches(')');
                let probe = if flag.is_empty() {
                    args(&[])
                } else {
                    args(&[flag])
                };
                assert!(
                    parse(&probe).is_ok(),
                    "unhandled sw_vers query in {}: {flag:?}",
                    path.display()
                );
                seen += 1;
            }
        }
        assert!(seen > 0, "the vendored makedefs no longer calls sw_vers?");
    }

    #[test]
    fn an_unknown_query_is_an_error_not_an_absence() {
        let err = parse(&args(&["-frobnicate"])).unwrap_err();
        assert!(err.contains("unsupported query"), "{err}");
    }

    #[test]
    fn the_environment_carries_the_version_makedefs_asks_for() {
        let env = environment();
        let version = values().product_version;
        assert_eq!(
            env.iter()
                .find(|(name, _)| *name == "HOST_OS_VERSION")
                .map(|(_, value)| value.as_str()),
            Some(version.as_str())
        );
    }

    /// The guard and the export are two halves of one fact: `MakeInc.cmd:358`
    /// takes `HOST_OS_VERSION` from `sw_vers` only when make sees no origin for
    /// it, and the shell forge hands a build supplies that origin. Both sides are
    /// read, so dropping either one fails here rather than halfway through a
    /// build. It reads the guard instead of running make because running GNU
    /// make from a test is what `Tools/ci/check-host-tools.sh` forbids
    /// (ADR-17).
    #[test]
    fn the_origin_guard_and_the_export_keep_make_off_sw_vers() {
        let cmd =
            Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Kernel/xnu/makedefs/MakeInc.cmd");
        let text = std::fs::read_to_string(&cmd).expect("the vendored MakeInc.cmd");
        assert!(
            text.contains("ifeq ($(origin HOST_OS_VERSION),undefined)"),
            "the origin guard is gone from {}",
            cmd.display()
        );
        assert!(
            environment()
                .iter()
                .any(|(name, _)| *name == "HOST_OS_VERSION"),
            "the shell no longer exports the value the guard looks for"
        );
    }
}
