// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
use crate::manifest::Manifest;
use std::collections::{BTreeMap, BTreeSet};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::OnceLock;

/// The licence policy of the tree, in one place: SYSTEM-DESIGN.md 2.1 with
/// ADR-24 (permissive first), ADR-17 (no GPL anywhere), ADR-22 (APSL-1.x) and
/// ADR-33. The shell gates read the same file, so `forge audit license`, the
/// manifest and source checks and the gates cannot drift (GAP-56).
const POLICY: &str = include_str!("../../ci/licence-policy.txt");

#[derive(Debug)]
struct Policy {
    allow: Vec<&'static str>,
    exception: Vec<&'static str>,
    prohibit: Vec<&'static str>,
    /// `(family, phrase)`: a licence text that names a prohibited family.
    text: Vec<(&'static str, &'static str)>,
}

/// Read the policy file exactly as licence-policy.sh does: a line is blank, a
/// comment starting in column one, `<kind> <id>` with one space and nothing
/// after it, or `text <family> <phrase>` whose phrase is words separated by
/// single spaces. Any other line is an error, so an indented or annotated line
/// cannot mean one thing to forge and another to the gates.
fn parse_policy(text: &'static str) -> Result<Policy, String> {
    let mut policy = Policy {
        allow: Vec::new(),
        exception: Vec::new(),
        prohibit: Vec::new(),
        text: Vec::new(),
    };
    // Split on \n only: a CRLF line keeps its \r and is refused, as the
    // shell reader refuses it.
    for (n, line) in text.split('\n').enumerate() {
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        if let Some(rest) = line.strip_prefix("text ") {
            let phrase = rest.split_once(' ').filter(|(family, phrase)| {
                !family.is_empty()
                    && phrase
                        .split(' ')
                        .all(|w| !w.is_empty() && !w.contains(|c: char| is_space(c) || c == '#'))
            });
            match phrase {
                Some(entry) => policy.text.push(entry),
                None => return Err(format!("licence-policy.txt:{}: cannot read: {line}", n + 1)),
            }
            continue;
        }
        let entry = line
            .split_once(' ')
            .filter(|(_, id)| !id.is_empty() && !id.contains(|c: char| is_space(c) || c == '#'));
        let list = match entry {
            Some(("allow", id)) => (&mut policy.allow, id),
            Some(("exception", id)) => (&mut policy.exception, id),
            Some(("prohibit", id)) => (&mut policy.prohibit, id),
            _ => return Err(format!("licence-policy.txt:{}: cannot read: {line}", n + 1)),
        };
        list.0.push(list.1);
    }
    if policy.allow.is_empty() || policy.prohibit.is_empty() {
        return Err(String::from(
            "licence-policy.txt lists no allow or no prohibit id",
        ));
    }
    if let Some((family, _)) = policy
        .text
        .iter()
        .find(|(family, _)| !policy.prohibit.contains(family))
    {
        return Err(format!(
            "licence-policy.txt: text family {family} is not a prohibit entry"
        ));
    }
    Ok(policy)
}

/// `POLICY` parsed once. It is compiled in, so a line it cannot read fails
/// every test that judges a licence.
fn policy() -> &'static Policy {
    static PARSED: OnceLock<Policy> = OnceLock::new();
    PARSED.get_or_init(|| parse_policy(POLICY).unwrap_or_else(|e| panic!("{e}")))
}

/// The accepted ids, for the error message that lists them.
pub(crate) fn allowed_ids() -> &'static [&'static str] {
    &policy().allow
}

const SPDX_TAG: &str = "SPDX-License-Identifier:";
const HEADER_LINES: usize = 5;
const LICENCE_TEXT_LINES: usize = 40;
const HEADER_BYTES: u64 = 8192;
const MAX_FILES: usize = 20_000;
const SKIP_DIRS: &[&str] = &["build", "target"];

/// Check every source file a component owns for a header and an allowed
/// licence (SYSTEM-DESIGN.md S01, ADR-22, ADR-24).
pub fn check(tree: &Path, manifests: &BTreeMap<String, Manifest>) -> Result<(), String> {
    let root = std::fs::canonicalize(tree).unwrap_or_else(|_| tree.to_path_buf());
    let vendored = vendored_paths(tree)?;
    let mut checked: BTreeSet<PathBuf> = BTreeSet::new();
    let mut failures = Vec::new();

    for m in manifests.values() {
        if !m.vendored.upstream.is_empty() {
            continue;
        }
        let dir = tree.join(m.source_dir());
        let mut found = Vec::new();
        walk(&root, &dir, &mut found);
        let mut matches: Vec<PathBuf> = found
            .into_iter()
            .filter(|rel| m.all_sources().any(|p| glob(p, rel)))
            .map(|rel| dir.join(rel))
            .collect();
        matches.sort();

        for path in matches {
            let Ok(real) = std::fs::canonicalize(&path) else {
                continue;
            };
            if !real.starts_with(&root) || !real.is_file() {
                continue;
            }
            if !checked.insert(real) {
                continue;
            }
            let shown = path.strip_prefix(tree).unwrap_or(&path);
            let shown = shown.to_string_lossy();
            if is_vendored(&shown, &vendored) {
                continue;
            }
            match judge_file(&path) {
                Verdict::Ok => {}
                verdict => failures.push(failure(&m.name, &shown, verdict)),
            }
        }
    }

    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures
            .iter()
            .map(|f| format!("error: {f}"))
            .collect::<Vec<_>>()
            .join("\n"))
    }
}

fn failure(component: &str, file: &str, verdict: Verdict) -> String {
    match verdict {
        Verdict::Missing => {
            format!("E-NO-SPDX: {file} ({component}): no SPDX-License-Identifier header")
        }
        Verdict::Prohibited(id) => {
            format!("E-LICENSE: {file} ({component}): licence '{id}' is prohibited (ADR-24)")
        }
        Verdict::NotAllowed(id) => format!(
            "E-LICENSE: {file} ({component}): licence '{id}' is not on the ADR-24 allowlist"
        ),
        Verdict::Text(name) => {
            format!("E-LICENSE: {file} ({component}): licence text names {name} (ADR-24)")
        }
        Verdict::Ok => String::new(),
    }
}

#[derive(Debug, PartialEq, Eq)]
enum Verdict {
    Ok,
    Missing,
    Prohibited(String),
    NotAllowed(String),
    Text(String),
}

fn judge_file(path: &Path) -> Verdict {
    let Ok(text) = read_header(path) else {
        return Verdict::Missing;
    };
    judge_text(&text)
}

fn judge_text(text: &str) -> Verdict {
    if let Some(expr) = header_expr(text) {
        return match verdict(expr) {
            Ok(()) => Verdict::Ok,
            Err(id) if prohibited(&id) => Verdict::Prohibited(id),
            Err(id) => Verdict::NotAllowed(id),
        };
    }
    match prohibited_text(text) {
        Some(name) => Verdict::Text(name),
        None => Verdict::Missing,
    }
}

fn read_header(path: &Path) -> std::io::Result<String> {
    let file = std::fs::File::open(path)?;
    let mut buf = Vec::new();
    file.take(HEADER_BYTES).read_to_end(&mut buf)?;
    Ok(String::from_utf8_lossy(&buf).into_owned())
}

fn header_expr(text: &str) -> Option<&str> {
    text.lines().take(HEADER_LINES).find_map(spdx_in_line)
}

/// The whitespace of bash's `[[:space:]]` under LC_ALL=C, which the shell
/// readers use: `char::is_ascii_whitespace` leaves out the vertical tab.
pub(crate) fn is_space(c: char) -> bool {
    matches!(c, ' ' | '\t' | '\n' | '\x0b' | '\x0c' | '\r')
}

/// The expression after the tag, with whitespace, `*` and `/` dropped from both
/// ends and a closing `-->` removed until neither is left. The vendored gate
/// reads a header with the same loop.
fn spdx_in_line(line: &str) -> Option<&str> {
    let at = line
        .to_ascii_lowercase()
        .find(&SPDX_TAG.to_ascii_lowercase())?;
    let mut value = &line[at + SPDX_TAG.len()..];
    loop {
        value = value.trim_matches(|c: char| is_space(c) || c == '*' || c == '/');
        match value.strip_suffix("-->") {
            Some(rest) => value = rest,
            None => break,
        }
    }
    if value.is_empty() {
        None
    } else {
        Some(value)
    }
}

/// The lines of a file we own that hold its SPDX header (SYSTEM-DESIGN.md 2.1).
const OWN_HEADER_LINES: usize = 2;

/// A file we own outside a component, judged by the rule of ADR-37 that
/// `Tools/ci/check-spdx.sh` applies too. Both read the first `HEADER_BYTES`
/// bytes and refuse a NUL there unless the file is exempt by name, which is
/// how a binary test fixture is admitted (ADR-131); the header lies in the
/// first two lines, which must end within those bytes, and is judged by the
/// policy. An exempt file
/// may go without a header, but one it has is judged all the same, and without
/// one its first lines must not be a prohibited licence text.
pub(crate) fn judge_owned(path: &Path, exempt: bool) -> Result<(), String> {
    let mut buf = Vec::new();
    std::fs::File::open(path)
        .and_then(|f| f.take(HEADER_BYTES + 1).read_to_end(&mut buf))
        .map_err(|e| format!("unreadable: {e}"))?;
    let longer = buf.len() as u64 > HEADER_BYTES;
    buf.truncate(HEADER_BYTES as usize);
    if buf.contains(&0) {
        return if exempt {
            Ok(())
        } else {
            Err(format!("a NUL byte in the first {HEADER_BYTES} bytes"))
        };
    }
    let text = String::from_utf8_lossy(&buf);
    if longer && text.matches('\n').count() < OWN_HEADER_LINES {
        return Err(format!(
            "the first {OWN_HEADER_LINES} lines run past {HEADER_BYTES} bytes"
        ));
    }
    match text.lines().take(OWN_HEADER_LINES).find_map(spdx_in_line) {
        Some(expr) => verdict(expr).map_err(|id| {
            let why = if prohibited(&id) {
                "is prohibited"
            } else {
                "is not on the accept list"
            };
            format!("SPDX '{expr}' {why}")
        }),
        None if exempt => match prohibited_text(&text) {
            Some(family) => Err(format!("licence text names {family}")),
            None => Ok(()),
        },
        None => Err(String::from("no SPDX-License-Identifier header")),
    }
}

/// Every prohibited family whose phrase the first lines hold, in policy order
/// and each once: a GPL text names the Library GPL too, so reporting only the
/// first match would name the wrong licence.
fn prohibited_text(text: &str) -> Option<String> {
    let head = text
        .lines()
        .take(LICENCE_TEXT_LINES)
        .collect::<Vec<_>>()
        .join("\n")
        .to_ascii_uppercase();
    let mut families: Vec<&str> = Vec::new();
    for (family, phrase) in &policy().text {
        if head.contains(&phrase.to_ascii_uppercase()) && !families.contains(family) {
            families.push(family);
        }
    }
    (!families.is_empty()).then(|| families.join(", "))
}

/// Whether the id names a prohibited family, matched as the shell gates'
/// copyleft() matches it. Case is ignored. A family counts where it starts the
/// id or follows a character that is not a letter, and is followed by the end, a
/// character that is not a letter, or a `v` not followed by a letter:
/// GPL-2.0-only, GPL_2.0, GPLv2, GPL2, LGPLv2.1+, GNU-GPL-2.0 and
/// LicenseRef-GPL-2.0 are GPL-family; GPLish, GPLvanity and xGPL are not.
pub(crate) fn prohibited(id: &str) -> bool {
    let id = id.to_ascii_lowercase();
    let bytes = id.as_bytes();
    let letter = |b: Option<&u8>| b.is_some_and(u8::is_ascii_lowercase);
    policy().prohibit.iter().any(|family| {
        let family = family.to_ascii_lowercase();
        id.match_indices(family.as_str()).any(|(at, _)| {
            let before = at.checked_sub(1).and_then(|i| bytes.get(i));
            let rest = &bytes[at + family.len()..];
            let ends = match rest.first() {
                Some(b'v') => !letter(rest.get(1)),
                first => !letter(first),
            };
            !letter(before) && ends
        })
    })
}

pub(crate) fn allowed(id: &str) -> bool {
    policy().allow.iter().any(|a| a.eq_ignore_ascii_case(id))
}

fn allowed_exception(id: &str) -> bool {
    policy()
        .exception
        .iter()
        .any(|a| a.eq_ignore_ascii_case(id))
}

/// Evaluate an SPDX expression like the shell gates do. A prohibited id
/// refuses the whole expression before the operators are read, so `MIT OR
/// GPL-2.0` fails like `GPL-2.0` (ADR-33). Otherwise OR passes on one accepted
/// branch, AND needs every branch, WITH needs its base licence and a listed
/// exception, and parentheses bind. An expression that does not parse to its
/// last token is refused whole: a reader that stopped early would judge
/// `MIT SSPL-1.0` or `MIT or SSPL-1.0` by its first id alone. Err names the
/// prohibited id, else the first refused id, else the malformed expression.
pub(crate) fn verdict(expr: &str) -> Result<(), String> {
    let toks = tokenize(expr);
    if toks.is_empty() {
        // An expression that names nothing grants nothing: a manifest with an
        // empty licence is refused here, as it was before the policy moved.
        return Err(String::new());
    }
    if let Some(id) = toks.iter().find(|t| prohibited(t)) {
        return Err(id.clone());
    }
    let mut parser = Parser {
        toks,
        pos: 0,
        bad: None,
        malformed: false,
    };
    let value = parser.or();
    if parser.malformed || parser.pos < parser.toks.len() {
        return Err(expr.trim().to_string());
    }
    if value {
        Ok(())
    } else {
        Err(parser.bad.unwrap_or_else(|| expr.trim().to_string()))
    }
}

fn tokenize(expr: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut cur = String::new();
    for ch in expr.chars() {
        match ch {
            '/' => {
                if !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
                out.push(String::from("OR"));
            }
            '(' | ')' => {
                if !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
                out.push(ch.to_string());
            }
            ' ' | '\t' | '\r' | '\n' => {
                if !cur.is_empty() {
                    out.push(std::mem::take(&mut cur));
                }
            }
            c => cur.push(c),
        }
    }
    if !cur.is_empty() {
        out.push(cur);
    }
    out
}

struct Parser {
    toks: Vec<String>,
    pos: usize,
    bad: Option<String>,
    malformed: bool,
}

/// Whether a token can stand where a licence or exception id goes.
fn is_id(tok: Option<&str>) -> bool {
    !matches!(tok, None | Some("AND" | "OR" | "WITH" | "(" | ")"))
}

impl Parser {
    fn peek(&self) -> Option<&str> {
        self.toks.get(self.pos).map(String::as_str)
    }

    fn refuse(&mut self, id: &str) -> bool {
        if self.bad.is_none() {
            self.bad = Some(id.to_string());
        }
        false
    }

    fn atom(&mut self) -> bool {
        let mut value = if self.peek() == Some("(") {
            self.pos += 1;
            let value = self.or();
            if self.peek() == Some(")") {
                self.pos += 1;
            } else {
                self.malformed = true;
            }
            value
        } else if is_id(self.peek()) {
            let token = self.toks[self.pos].clone();
            self.pos += 1;
            allowed(&token) || self.refuse(&token)
        } else {
            self.malformed = true;
            return false;
        };
        // The exception adds permission, so the base licence decides, but only
        // an exception the policy lists is read.
        if self.peek() == Some("WITH") {
            let exception = self.toks.get(self.pos + 1).cloned();
            self.pos = (self.pos + 2).min(self.toks.len());
            match exception {
                Some(e) if is_id(Some(&e)) => {
                    value = (allowed_exception(&e) || self.refuse(&e)) && value;
                }
                _ => self.malformed = true,
            }
        }
        value
    }

    fn and(&mut self) -> bool {
        let mut all = self.atom();
        while self.peek() == Some("AND") {
            self.pos += 1;
            let value = self.atom();
            all = all && value;
        }
        all
    }

    fn or(&mut self) -> bool {
        let mut any = self.and();
        while self.peek() == Some("OR") {
            self.pos += 1;
            let value = self.and();
            any = any || value;
        }
        any
    }
}

fn vendored_paths(tree: &Path) -> Result<Vec<String>, String> {
    crate::vendors::paths(tree).map_err(|e| format!("error: E-VENDORS: {e}"))
}

fn is_vendored(rel: &str, vendored: &[String]) -> bool {
    vendored.iter().any(|v| {
        rel == v
            || rel
                .strip_prefix(v.as_str())
                .is_some_and(|r| r.starts_with('/'))
    })
}

fn walk(root: &Path, dir: &Path, out: &mut Vec<String>) {
    let Ok(dir) = dir.canonicalize() else {
        return;
    };
    if !dir.starts_with(root) {
        return;
    }
    collect(&dir, &dir, out);
}

fn collect(root: &Path, dir: &Path, out: &mut Vec<String>) {
    if out.len() >= MAX_FILES {
        return;
    }
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    let mut entries: Vec<_> = entries.flatten().collect();
    entries.sort_by_key(|e| e.file_name());
    for entry in entries {
        if out.len() >= MAX_FILES {
            return;
        }
        let Ok(kind) = entry.file_type() else {
            continue;
        };
        if kind.is_symlink() {
            continue;
        }
        let name = entry.file_name();
        let name = name.to_string_lossy();
        if name.starts_with('.') || SKIP_DIRS.contains(&name.as_ref()) {
            continue;
        }
        let path = entry.path();
        if kind.is_dir() {
            collect(root, &path, out);
        } else if kind.is_file() {
            if let Ok(rel) = path.strip_prefix(root) {
                out.push(
                    rel.to_string_lossy()
                        .replace(std::path::MAIN_SEPARATOR, "/"),
                );
            }
        }
    }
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_nul_byte_passes_only_for_a_named_exemption() {
        let path = std::env::temp_dir().join(format!("forge-license-nul-{}", std::process::id()));
        std::fs::write(&path, [0x1f, 0x8b, 0x08, 0x00, 0x00]).unwrap();
        let owned = judge_owned(&path, false);
        let exempt = judge_owned(&path, true);
        std::fs::remove_file(&path).unwrap();
        assert!(owned.unwrap_err().contains("NUL"));
        assert_eq!(exempt, Ok(()));
    }

    #[test]
    fn a_line_identifier_is_read_after_the_tag() {
        assert_eq!(spdx_in_line("// SPDX-License-Identifier: MIT"), Some("MIT"));
        assert_eq!(
            spdx_in_line("/* SPDX-License-Identifier: BSD-2-Clause */"),
            Some("BSD-2-Clause")
        );
        assert_eq!(spdx_in_line("# spdx-license-identifier: ISC"), Some("ISC"));
        assert_eq!(spdx_in_line("/* no licence */"), None);
        // The same loop as the vendored gate: closers until none is left, and
        // ASCII whitespace only.
        assert_eq!(
            spdx_in_line("<!-- SPDX-License-Identifier: MIT -->-->"),
            Some("MIT")
        );
        assert_eq!(
            spdx_in_line("// SPDX-License-Identifier: MIT\u{a0}"),
            Some("MIT\u{a0}")
        );
    }

    #[test]
    fn the_header_window_is_a_few_lines() {
        let text = "/*\n * copyright\n * SPDX-License-Identifier: MIT\n */\nint x;\n";
        assert_eq!(header_expr(text), Some("MIT"));
        let late = "\n\n\n\n\nSPDX-License-Identifier: MIT\n";
        assert_eq!(header_expr(late), None);
    }

    /// The expressions the shell library is held to as well
    /// (Tests/gates/planted.sh): the list lives once, and each language applies
    /// the same rule to it, so a case where the two disagree is a defect.
    #[test]
    fn expressions_follow_the_shared_rule() {
        assert_eq!(verdict("MIT"), Ok(()));
        assert_eq!(verdict("MIT OR Apache-2.0"), Ok(()));
        assert_eq!(verdict("MIT AND Apache-2.0"), Ok(()));
        assert_eq!(verdict("MIT/Apache-2.0"), Ok(()));
        assert_eq!(verdict("(MIT OR Apache-2.0)"), Ok(()));
        assert_eq!(verdict("Apache-2.0 WITH LLVM-exception"), Ok(()));
        // An expression that names no licence grants none.
        assert_eq!(verdict(""), Err(String::new()));
        assert_eq!(
            verdict("MIT AND GPL-2.0-only"),
            Err(String::from("GPL-2.0-only"))
        );
        // The owner's rule (SYSTEM-DESIGN.md 2.1): a copyleft term refuses the
        // expression however it is combined, so OR does not rescue it. This
        // reverses the earlier "OR passes on any branch" for copyleft (GAP-56).
        assert_eq!(
            verdict("GPL-2.0-only OR MIT"),
            Err(String::from("GPL-2.0-only"))
        );
        assert_eq!(
            verdict("MIT OR GPL-2.0-or-later"),
            Err(String::from("GPL-2.0-or-later"))
        );
        assert_eq!(verdict("(MIT OR Apache-2.0) WITH LLVM-exception"), Ok(()));
        assert_eq!(
            verdict("LGPL-2.1-or-later"),
            Err(String::from("LGPL-2.1-or-later"))
        );
        assert_eq!(
            verdict("(MIT OR ISC) AND MPL-2.0"),
            Err(String::from("MPL-2.0"))
        );
        assert_eq!(verdict("Foo-1.0"), Err(String::from("Foo-1.0")));
        // An expression must parse to its last token, or an unlisted id after
        // the first would never be judged.
        for malformed in [
            "MIT Foo",
            "MIT or Foo",
            "MIT OR",
            "(MIT",
            "MIT )",
            "MIT WITH",
        ] {
            assert_eq!(verdict(malformed), Err(malformed.to_string()));
        }
        // A legacy copyleft spelling is still copyleft inside OR, and WITH
        // takes only a listed exception.
        assert_eq!(verdict("MIT OR GPLv2"), Err(String::from("GPLv2")));
        assert_eq!(
            verdict("MIT OR LicenseRef-GPL-2.0"),
            Err(String::from("LicenseRef-GPL-2.0"))
        );
        assert_eq!(verdict("MIT WITH SSPL-1.0"), Err(String::from("SSPL-1.0")));
        // Case folds in ASCII only, and only ASCII whitespace separates tokens.
        assert_eq!(verdict("M\u{130}T"), Err(String::from("M\u{130}T")));
        assert_eq!(verdict("MIT\r"), Ok(()));
        assert_eq!(verdict("MIT\nGPL-2.0"), Err(String::from("GPL-2.0")));
        assert_eq!(
            verdict("MIT\u{a0}OR\u{a0}ISC"),
            Err(String::from("MIT\u{a0}OR\u{a0}ISC"))
        );
    }

    #[test]
    fn the_policy_file_has_one_reading() {
        assert!(parse_policy(POLICY).is_ok());
        for bad in [
            "allow MIT\n  allow SSPL-1.0\nprohibit GPL\n",
            "allow MIT # pending ADR\nprohibit GPL\n",
            "allow MIT\r\nprohibit GPL\n",
            "allow MIT\x0b\nprohibit GPL\n",
            "allow MIT\nprohibit GPL\ntext GPL GNU  GENERAL PUBLIC LICENSE\n",
            "allow MIT\nprohibit GPL\ntext GPL\n",
            "allow MIT\nprohibit GPL\ntext MPL MOZILLA PUBLIC LICENSE\n",
        ] {
            assert!(parse_policy(bad).is_err(), "read {bad:?}");
        }
    }

    #[test]
    fn the_prohibited_list_matches_families() {
        assert!(prohibited("GPL-2.0-only"));
        assert!(prohibited("gpl-3.0-or-later"));
        assert!(prohibited("LGPL-2.1-only"));
        assert!(prohibited("AGPL-3.0-only"));
        assert!(prohibited("MPL-2.0"));
        assert!(prohibited("CC-BY-SA-4.0"));
        assert!(prohibited("GPL"));
        assert!(prohibited("GPL-2.0+"));
        // Legacy spellings carry no `-` before the version.
        assert!(prohibited("GPLv2"));
        assert!(prohibited("GPL2"));
        assert!(prohibited("LGPLv2.1+"));
        assert!(prohibited("GPL_2.0"));
        assert!(prohibited("GNU-GPL-2.0"));
        assert!(prohibited("DocumentRef-spdx:LicenseRef-LicenseRef-GPL-2.0"));
        // A family followed by other letters is another id.
        assert!(!prohibited("GPLvanity"));
        assert!(!prohibited("xGPL-2.0"));
        assert!(!prohibited("GPLGPL-2.0"));
        assert!(prohibited("-GPL-2.0"));
        assert!(!prohibited("GPLish"));
        assert!(!prohibited("MIT"));
        assert!(!prohibited("BSD-2-Clause"));
        assert!(!prohibited("Apache-2.0"));
        assert!(!prohibited("CC0-1.0"));
    }

    #[test]
    fn prohibited_text_is_reported_without_a_header() {
        let text = "Copyright (c) 2026\n\nGNU General Public License version 2\n";
        assert_eq!(judge_text(text), Verdict::Text("GPL".into()));
        let lesser = "GNU Lesser General Public License version 2.1\n";
        assert_eq!(judge_text(lesser), Verdict::Text("LGPL".into()));
        let library = "GNU LIBRARY GENERAL PUBLIC LICENSE\nVersion 2, June 1991\n";
        assert_eq!(judge_text(library), Verdict::Text("LGPL".into()));
        // GPL-2.0 points at the Library GPL in its preamble: both are named.
        let gpl2 = "GNU GENERAL PUBLIC LICENSE\n\n(Some other Free Software Foundation \
                    software is covered by\nthe GNU Library General Public License instead.)\n";
        assert_eq!(judge_text(gpl2), Verdict::Text("LGPL, GPL".into()));
        let by_sa = "Attribution-ShareAlike 4.0 International Public License\n";
        assert_eq!(judge_text(by_sa), Verdict::Text("CC-BY-SA".into()));
        assert_eq!(judge_text("int x;\n"), Verdict::Missing);
    }

    #[test]
    fn a_header_decides_before_the_text() {
        assert_eq!(
            judge_text("// SPDX-License-Identifier: MIT\nGPL mention is prose\n"),
            Verdict::Ok
        );
        assert_eq!(
            judge_text("// SPDX-License-Identifier: MPL-2.0\n"),
            Verdict::Prohibited(String::from("MPL-2.0"))
        );
        assert_eq!(
            judge_text("// SPDX-License-Identifier: Foo-1.0\n"),
            Verdict::NotAllowed(String::from("Foo-1.0"))
        );
    }

    #[test]
    fn source_patterns_match_like_ninja() {
        assert!(glob("src/**.c", "src/a.c"));
        assert!(glob("src/**.c", "src/x/y.c"));
        assert!(glob("**.c", "a.c"));
        assert!(glob("*.c", "a.c"));
        assert!(!glob("*.c", "src/a.c"));
        assert!(!glob("src/**.c", "src/a.h"));
        assert!(glob("include/**.h", "include/hello.h"));
        assert!(glob("main.c", "main.c"));
    }

    #[test]
    fn vendored_paths_are_prefix_matched() {
        let vendored = vec![String::from("Kernel/xnu")];
        assert!(is_vendored("Kernel/xnu/bsd/kern.c", &vendored));
        assert!(is_vendored("Kernel/xnu", &vendored));
        assert!(!is_vendored("Kernel/xnu2/kern.c", &vendored));
    }
}
