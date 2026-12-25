// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! The install list of a component (`install_list` in its manifest): the
//! files it stages into its part of the per-build sysroot, where the path a
//! file lands on is not the path it has in the sources. Apple's projects
//! install a header from wherever it lies to `usr/include`,
//! `usr/local/include` or a framework's `PrivateHeaders`, and xnu runs each
//! one through unifdef on the way; the list records that, one file per line.
//!
//! ```text
//! # comment
//! set <name> <unifdef flag>...
//! strip <begin> <end>
//! <arch> <set> <to> <from>
//! ```
//!
//! `strip` is for Libc, whose headers keep library-only passages between a
//! `//Begin-Libc` and an `//End-Libc` line that its install deletes: in every
//! row after it, each block from a line that is exactly `begin` to the next
//! that is exactly `end` is left out, before any unifdef.
//! `arch` is an architecture of the target table, or `*` for all of them.
//! `set` names the unifdef flags to run the file through, or is `-` for a
//! plain copy. `to` is relative to `sysroot/<component>/`. `from` is relative
//! to the component's sources, or `gen:<path>` for an output of one of its
//! `generate` steps. A `from` with a wildcard stages every match, and `to`
//! is then the directory the part of each path after the pattern's literal
//! directory lands in.

use std::collections::BTreeMap;

#[derive(Debug, PartialEq, Eq, Clone)]
pub struct Row {
    /// Empty for every architecture.
    pub arch: String,
    /// The unifdef flags, or None for a copy.
    pub unifdef: Option<Vec<String>>,
    /// The begin and end lines of the blocks to leave out, if any.
    pub strip: Option<(String, String)>,
    pub to: String,
    pub from: String,
    pub generated: bool,
}

/// Reads a list. `what` names the file in an error.
pub fn parse(text: &str, what: &str) -> Result<Vec<Row>, String> {
    let bad = |line: usize, why: &str| format!("error: E-SCHEMA: {what}:{line}: {why}");
    let mut sets: BTreeMap<&str, Vec<String>> = BTreeMap::new();
    let mut strip: Option<(String, String)> = None;
    let mut rows = Vec::new();
    for (index, line) in text.lines().enumerate() {
        let n = index + 1;
        let words: Vec<&str> = line.split_whitespace().collect();
        match words.as_slice() {
            [] => {}
            [first, ..] if first.starts_with('#') => {}
            ["set", name, flags @ ..] => {
                if *name == "-" || flags.is_empty() {
                    return Err(bad(
                        n,
                        "a set needs a name other than '-' and at least one flag",
                    ));
                }
                let flags = flags.iter().map(|f| f.to_string()).collect();
                if sets.insert(name, flags).is_some() {
                    return Err(bad(n, &format!("set '{name}' is defined twice")));
                }
            }
            ["strip", begin, end] => {
                if strip.is_some() {
                    return Err(bad(n, "a list has one strip line"));
                }
                strip = Some((begin.to_string(), end.to_string()));
            }
            [arch, set, to, from] => {
                let unifdef = match *set {
                    "-" => None,
                    name => Some(
                        sets.get(name)
                            .ok_or_else(|| bad(n, &format!("set '{name}' is not defined above")))?
                            .clone(),
                    ),
                };
                let (from, generated) = match from.strip_prefix("gen:") {
                    Some(rest) => (rest, true),
                    None => (*from, false),
                };
                for path in [to, &from] {
                    if !is_plain(path) {
                        return Err(bad(
                            n,
                            &format!("'{path}' must be a relative path of plain names"),
                        ));
                    }
                }
                if to.contains('*') || (generated && from.contains('*')) {
                    return Err(bad(n, "only a source path may hold a wildcard"));
                }
                rows.push(Row {
                    arch: if *arch == "*" {
                        String::new()
                    } else {
                        arch.to_string()
                    },
                    unifdef,
                    strip: strip.clone(),
                    to: to.to_string(),
                    from: from.to_string(),
                    generated,
                });
            }
            _ => {
                return Err(bad(
                    n,
                    "expected 'set <name> <flag>...', 'strip <begin> <end>' or '<arch> <set> <to> <from>'",
                ))
            }
        }
    }
    Ok(rows)
}

/// `bytes` without its blocks: every line that is exactly `begin`, the lines
/// after it, and the first of them that is exactly `end`. This is what Libc's
/// `strip-header.ed` does to an installed header. A block that never ends is
/// an error, as it is for ed.
pub fn strip(bytes: &[u8], begin: &str, end: &str) -> Result<Vec<u8>, String> {
    let mut out = Vec::with_capacity(bytes.len());
    let mut open: Option<usize> = None;
    for (index, line) in bytes.split_inclusive(|b| *b == b'\n').enumerate() {
        let text = line.strip_suffix(b"\n").unwrap_or(line);
        match open {
            None if text == begin.as_bytes() => open = Some(index + 1),
            None => out.extend_from_slice(line),
            Some(_) if text == end.as_bytes() => open = None,
            Some(_) => {}
        }
    }
    match open {
        Some(line) => Err(format!(
            "the '{begin}' on line {line} has no '{end}' line after it"
        )),
        None => Ok(out),
    }
}

/// No `.`, `..` or empty component and no leading `/`: the path stays under
/// the directory it is read against.
fn is_plain(path: &str) -> bool {
    !path.is_empty() && path.split('/').all(|name| !matches!(name, "" | "." | ".."))
}

/// Where a file matched by the wildcard pattern `from` lands under `to`: the
/// part of its path after the pattern's leading directories that hold no
/// wildcard. `include/**.h` puts `include/sys/a.h` at `<to>/sys/a.h`.
pub fn landing(to: &str, pattern: &str, file: &str) -> String {
    let literal = pattern
        .split('/')
        .take_while(|part| !part.contains(['*', '?']))
        .count();
    let rest: Vec<&str> = file.split('/').skip(literal).collect();
    format!("{}/{}", to.trim_end_matches('/'), rest.join("/"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_list_holds_sets_copies_and_generated_files() {
        let rows = parse(
            "# xnu\nset user -UKERNEL -DX\n* user usr/include/sys/a.h bsd/sys/a.h\n\
             arm64 - usr/include/arm/b.h bsd/arm/b.h\n* - usr/include/sys/s.h gen:s.h\n",
            "list",
        )
        .unwrap();
        assert_eq!(rows.len(), 3);
        assert_eq!(
            rows[0].unifdef,
            Some(vec![String::from("-UKERNEL"), String::from("-DX")])
        );
        assert_eq!(rows[0].arch, "");
        assert_eq!((rows[1].arch.as_str(), &rows[1].unifdef), ("arm64", &None));
        assert!(rows[2].generated && rows[2].from == "s.h");
    }

    #[test]
    fn a_bad_line_is_named() {
        for (text, why) in [
            ("* user a b\n", "is not defined"),
            ("set user -U\nset user -D\n", "defined twice"),
            ("* - ../a b\n", "plain names"),
            ("* - /a b\n", "plain names"),
            ("* - a/*.h b\n", "wildcard"),
            ("* - a\n", "expected"),
            ("set -\n", "needs a name"),
        ] {
            let err = parse(text, "list").unwrap_err();
            assert!(
                err.contains("E-SCHEMA: list:") && err.contains(why),
                "{err}"
            );
        }
    }

    #[test]
    fn strip_applies_to_the_rows_after_it_and_leaves_out_whole_blocks() {
        let rows = parse(
            "* - a.h a.h\nstrip //Begin-Libc //End-Libc\n* - b.h b.h\n",
            "list",
        )
        .unwrap();
        assert_eq!(rows[0].strip, None);
        assert_eq!(
            rows[1].strip,
            Some((String::from("//Begin-Libc"), String::from("//End-Libc")))
        );
        let err = parse("strip a b\nstrip a b\n", "list").unwrap_err();
        assert!(err.contains("list:2: a list has one strip line"), "{err}");

        let cut = |text: &str| strip(text.as_bytes(), "//Begin-Libc", "//End-Libc");
        assert_eq!(
            cut("a\n//Begin-Libc\nb\n//Begin-Libc\n//End-Libc\nc\n //End-Libc\n//End-Libc x\nd")
                .unwrap(),
            b"a\nc\n //End-Libc\n//End-Libc x\nd"
        );
        assert_eq!(cut("a\n//End-Libc\n").unwrap(), b"a\n//End-Libc\n");
        assert_eq!(cut("x\n//Begin-Libc\ny\n//End-Libc").unwrap(), b"x\n");
        let err = cut("a\n//Begin-Libc\nb\n").unwrap_err();
        assert!(err.contains("line 2 has no '//End-Libc'"), "{err}");
    }

    #[test]
    fn a_wildcard_match_keeps_its_path_below_the_literal_part() {
        assert_eq!(
            landing("usr/include", "include/**.h", "include/sys/a.h"),
            "usr/include/sys/a.h"
        );
        assert_eq!(landing("usr/include/", "*.h", "a.h"), "usr/include/a.h");
        assert_eq!(
            landing("usr/local/include/os", "private/os/*.h", "private/os/x.h"),
            "usr/local/include/os/x.h"
        );
    }
}
