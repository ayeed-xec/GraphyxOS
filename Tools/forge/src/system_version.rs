// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge system-version <out>`: /System/Library/CoreServices/SystemVersion.plist
//! of an image, a `generate` step of `Manifests/SystemVersion` (ADR-841).
//!
//! Programs look up the product name, version and build there and compare them, so
//! those are macOS's. The version is the one forge stamps into every binary
//! (`flags::DEPLOYMENT`), so an image cannot state another than its programs carry.
//! The copyright says who made the system, and that is ours.

use crate::{flags, hostinfo};

/// What the kernel's `kern.osproductversion` holds beside its NUL; launchd refuses
/// a file with a longer value.
const MAX_LENGTH: usize = 47;

const COPYRIGHT: &str = "Copyright (c) 2026 The GRAPHYX Authors";

fn plist(name: &str, version: &str, build: &str) -> Result<String, String> {
    // The iOS version that Mac Catalyst programs are answered: since macOS 26 the
    // major and minor of macOS itself (26.6 on 26.6.2, probe R282).
    let support = version.splitn(3, '.').take(2).collect::<Vec<_>>().join(".");
    let mut text = String::from(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\
         <!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \
         \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n\
         <plist version=\"1.0\">\n<dict>\n",
    );
    for (key, value) in [
        ("ProductBuildVersion", build),
        ("ProductCopyright", COPYRIGHT),
        ("ProductName", name),
        ("ProductUserVisibleVersion", version),
        ("ProductVersion", version),
        ("iOSSupportVersion", &support),
    ] {
        if value.is_empty()
            || value.len() > MAX_LENGTH
            || value.contains(|c: char| c.is_control() || matches!(c, '<' | '>' | '&'))
        {
            return Err(format!("error: system-version: {key} is '{value}'"));
        }
        text.push_str(&format!("\t<key>{key}</key>\n\t<string>{value}</string>\n"));
    }
    text.push_str("</dict>\n</plist>\n");
    Ok(text)
}

/// Writes the constants, not `hostinfo::values()`: the environment may change what
/// a build is told about its host, and not what an image says it is.
pub fn run(out: &str) -> Result<(), String> {
    let text = plist(
        hostinfo::PRODUCT_NAME,
        flags::DEPLOYMENT,
        hostinfo::BUILD_VERSION,
    )?;
    std::fs::write(out, text).map_err(|e| format!("error: write {out}: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn value<'a>(text: &'a str, key: &str) -> &'a str {
        let (_, rest) = text
            .split_once(&format!("<key>{key}</key>\n\t<string>"))
            .expect(key);
        rest.split_once("</string>").expect(key).0
    }

    #[test]
    fn what_programs_look_up_is_macos_and_who_made_it_is_ours() {
        let text = plist(
            hostinfo::PRODUCT_NAME,
            flags::DEPLOYMENT,
            hostinfo::BUILD_VERSION,
        )
        .unwrap();
        assert_eq!(value(&text, "ProductName"), "macOS");
        assert_eq!(value(&text, "ProductVersion"), flags::DEPLOYMENT);
        assert_eq!(value(&text, "ProductUserVisibleVersion"), flags::DEPLOYMENT);
        assert_eq!(value(&text, "ProductBuildVersion"), "25F71");
        assert_eq!(value(&text, "ProductCopyright"), COPYRIGHT);
        assert_eq!(value(&text, "iOSSupportVersion"), flags::DEPLOYMENT);
        assert!(!text.contains("Apple Inc"));
        let text = plist("macOS", "26.6.2", "25G83").unwrap();
        assert_eq!(value(&text, "ProductVersion"), "26.6.2");
        assert_eq!(value(&text, "iOSSupportVersion"), "26.6");
    }

    #[test]
    fn a_value_that_would_break_the_file_is_refused() {
        assert!(plist("macOS", "", "25F71").is_err());
        assert!(plist("macOS", "26.5</string>", "25F71").is_err());
        assert!(plist("macOS", "26.5\n", "25F71").is_err());
        assert!(plist("macOS", "26.5", &"2".repeat(MAX_LENGTH)).is_ok());
        assert!(plist("macOS", "26.5", &"2".repeat(MAX_LENGTH + 1)).is_err());
    }
}
