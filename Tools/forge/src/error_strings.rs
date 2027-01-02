// SPDX-License-Identifier: APSL-2.0
// Copyright (c) 2003-2004,2006,2008,2012,2014 Apple Inc. All Rights Reserved.
// Copyright (c) 2026 The GRAPHYX Authors
//
// @APPLE_LICENSE_HEADER_START@
//
// This file contains Original Code and/or Modifications of Original Code
// as defined in and that are subject to the Apple Public Source License
// Version 2.0 (the 'License'). You may not use this file except in
// compliance with the License. Please obtain a copy of the License at
// http://www.opensource.apple.com/apsl/ and read it before using this
// file.
//
// The Original Code and all software distributed under the License are
// distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
// EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
// INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
// Please see the License for the specific language governing rights and
// limitations under the License.
//
// @APPLE_LICENSE_HEADER_END@

//! `forge error-strings`: the texts of Security.framework's errors.
//!
//! `SecErrorMessages.strings` is not in Apple's project as a file. Apple's
//! build writes it from the comments beside the error numbers in the headers,
//! with the Perl script `OSX/lib/generateErrStrings.pl`, which cannot run in
//! this tree's build (ADR-17 keeps the interpreter out). This file is a port of
//! that script, so it carries the project's licence (ADR-39).
//!
//! An error has its text in one of two places: after the value, on the same
//! line, or in the comment above it. With `debug` the name stands for a text
//! that is missing, which gives `SecDebugErrorMessages.strings`. The port writes
//! the same bytes as the script, with the empty keys it gives to values that are
//! not numbers; no lookup asks for those.

use std::path::Path;

const USAGE: &str = "usage: forge error-strings <user|debug> <out> <header>...";

const PREFIXES: [&str; 6] = [
    "CSSM_ERRCODE",
    "CSSMERR_",
    "errSec",
    "errCS",
    "errAuth",
    "errSSL",
];

pub fn run(args: &[String]) -> Result<(), String> {
    let (debug, out, headers) = match args {
        [mode, out, headers @ ..] if !headers.is_empty() && mode == "user" => (false, out, headers),
        [mode, out, headers @ ..] if !headers.is_empty() && mode == "debug" => (true, out, headers),
        _ => return Err(String::from(USAGE)),
    };
    let mut source = String::new();
    for header in headers {
        let bytes = std::fs::read(header)
            .map_err(|e| format!("error: forge error-strings: {header}: {e}"))?;
        // The script reads bytes; a comment outside ASCII is text in Latin-1 to it.
        source.extend(bytes.iter().map(|&b| char::from(b)));
    }
    let text = strings(&source, debug);
    if text.is_empty() {
        return Err(String::from(
            "error: forge error-strings: the headers have no error with a text",
        ));
    }
    let mut bytes = vec![0xfe, 0xff];
    bytes.extend(text.encode_utf16().flat_map(u16::to_be_bytes));
    if let Some(dir) = Path::new(out).parent() {
        std::fs::create_dir_all(dir)
            .map_err(|e| format!("error: forge error-strings: {}: {e}", dir.display()))?;
    }
    std::fs::write(out, bytes).map_err(|e| format!("error: forge error-strings: {out}: {e}"))
}

/// The strings file for every error of `source`.
fn strings(source: &str, debug: bool) -> String {
    let mut out = String::new();
    // The script reads up to each `};` and looks for the first enum in that piece.
    for piece in source.split_inclusive("};") {
        if let Some(body) = enum_body(piece) {
            entries(body, debug, &mut out);
        }
    }
    out
}

/// What stands between the braces of the first `enum {` or `CF_ENUM(OSStatus) {`
/// that begins a line and ends with the piece.
fn enum_body(piece: &str) -> Option<&str> {
    for (at, _) in piece.match_indices('\n') {
        let line = piece[at..].trim_start();
        let Some(rest) = line
            .strip_prefix("enum")
            .or_else(|| line.strip_prefix("CF_ENUM(OSStatus)"))
        else {
            continue;
        };
        let Some(body) = rest.trim_start().strip_prefix('{') else {
            continue;
        };
        if let Some(end) = body.find('}') {
            if body[end..].starts_with("};") {
                return Some(body[..end].trim_start());
            }
        }
    }
    None
}

fn entries(mut rest: &str, debug: bool, out: &mut String) {
    while !rest.is_empty() {
        rest = rest.trim_start();
        let mut above = String::new();
        if let Some(comment) = rest.strip_prefix("/*") {
            if let Some(end) = comment.find("*/") {
                above = clean(&comment[..end]);
                rest = &comment[end + 2..];
            }
        }
        if rest.is_empty() {
            return;
        }
        // The script drops a line with a C++ comment anywhere after this point.
        if rest.contains("//") {
            rest = after_line(rest);
            continue;
        }
        let (name, value) = name_and_value(rest);
        rest = after_entry(rest);
        let beside = clean(comment_beside(rest));
        rest = after_line(rest);

        let text = if !beside.is_empty() {
            beside
        } else if !above.is_empty() {
            above
        } else if debug {
            String::from(name)
        } else {
            continue;
        };
        if is_error(name) {
            out.push_str(&format!("/* {name} */\n\"{value}\" = \"{text}\";\n\n"));
        }
    }
}

/// The next identifier, and the next number that an identifier is set to. Like the
/// script, this takes the value of a later entry for one that is set to a name.
fn name_and_value(text: &str) -> (&str, &str) {
    let word = |c: char| c.is_ascii_alphanumeric() || c == '_';
    let Some(start) = text.find(|c: char| c.is_ascii_alphabetic() || c == '_') else {
        return ("", "");
    };
    let name = &text[start..];
    let name = &name[..name.find(|c| !word(c)).unwrap_or(name.len())];
    let value = text.match_indices('=').find_map(|(at, _)| {
        let before = text[..at].trim_end();
        let run = &before[before.rfind(|c| !word(c)).map_or(0, |at| at + 1)..];
        if run.chars().all(|c| c.is_ascii_digit()) {
            return None;
        }
        let rest = text[at + 1..].trim_start();
        let end = rest.find(',')?;
        let digits = rest[..end].strip_prefix('-').unwrap_or(&rest[..end]);
        digits
            .chars()
            .all(|c| c.is_ascii_digit())
            .then_some(&rest[..end])
    });
    (name, value.unwrap_or(""))
}

/// What follows the comma, the end of the line or the start of a comment that
/// ends an entry.
fn after_entry(text: &str) -> &str {
    let comma = text.find(',').map(|at| at + 1);
    // Without a comma the script looks for the other two.
    let other = || {
        let line = text.find('\n').map(|at| at + 1);
        let comment = text.find("/*").map(|at| at + 2);
        match (line, comment) {
            (Some(a), Some(b)) => Some(a.min(b)),
            (a, b) => a.or(b),
        }
    };
    comma.or_else(other).map_or("", |at| &text[at..])
}

/// The comment that follows on the same line.
fn comment_beside(text: &str) -> &str {
    let line = text.split('\n').next().unwrap_or("");
    line.trim_start_matches([' ', '\t'])
        .strip_prefix("/*")
        .and_then(|comment| comment.rfind("*/").map(|end| &comment[..end]))
        .unwrap_or("")
}

fn after_line(text: &str) -> &str {
    text.find('\n').map_or("", |at| &text[at + 1..])
}

fn is_error(name: &str) -> bool {
    PREFIXES.iter().any(|prefix| {
        name.match_indices(prefix).any(|(at, _)| {
            name[at + prefix.len()..].starts_with(|c: char| c.is_ascii_alphabetic() || c == '_')
        })
    })
}

/// A comment as a text: one space for a run of them, and `\"` for a quote.
fn clean(comment: &str) -> String {
    let mut out = String::new();
    let mut blanks: Vec<char> = Vec::new();
    for c in comment.trim().chars() {
        if c.is_ascii_whitespace() {
            blanks.push(c);
            continue;
        }
        match blanks.as_slice() {
            [] => {}
            [one] => out.push(*one),
            _ => out.push(' '),
        }
        blanks.clear();
        if c == '"' {
            out.push('\\');
        }
        out.push(c);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    const HEADER: &str = "\n\
        enum { kOther = 1, /* not an error */\n};\n\
        CF_ENUM(OSStatus)\n{\n    \
        errSecSuccess = 0, /* No error. */\n    \
        errSecOld __attribute__((deprecated(\"x\"))) = errSecSuccess,\n    \
        errSecParam = -50, /* A \"bad\"   value. */\n    \
        errSecSilent = -51,\n\
        \n    /* Above\n       the value. */\n    \
        errSecAbove = -52,\n    \
        errSecLast = -53 /* No comma. */\n};\n";

    #[test]
    fn the_text_is_beside_the_value_or_above_it() {
        let text = strings(HEADER, false);
        assert!(text.starts_with("/* errSecSuccess */\n\"0\" = \"No error.\";\n\n"));
        assert!(text.contains("\"-50\" = \"A \\\"bad\\\" value.\";"));
        assert!(text.contains("\"-52\" = \"Above the value.\";"));
        assert!(!text.contains("errSecSilent"));
        assert!(!text.contains("kOther"));
    }

    #[test]
    fn debug_names_an_error_without_a_text() {
        assert!(strings(HEADER, true).contains("\"-51\" = \"errSecSilent\";"));
    }

    #[test]
    fn a_header_without_errors_has_no_strings() {
        assert_eq!(strings("\nenum { kOther = 1, /* text */\n};\n", false), "");
    }
}
