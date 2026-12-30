// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Validates an entitlements XML plist with the same grammar and limits as the
//! kernel reader (Kernel/Extensions/Image4/src/entitlements_xml.c), so that
//! `forge codesign --entitlements` refuses to sign a plist the kernel would
//! refuse at boot. Bounds: 16 KiB blob including its 8-byte header, nesting 16,
//! 256 keys, 1024 nodes, 1024 bytes of text.

use std::collections::HashSet;

pub const MAX_BLOB: usize = 16384;
pub const BLOB_HEADER: usize = 8;
pub const MAX_DEPTH: usize = 16;
pub const MAX_KEYS: usize = 256;
pub const MAX_NODES: usize = 1024;
pub const MAX_TEXT: usize = 1024;
const MAX_INTEGER: usize = 32;

#[derive(Clone, Copy)]
enum Charset {
    Plain,
    Real,
    Date,
    Base64,
}

/// Checks that `xml` would be accepted as the CSSLOT_ENTITLEMENTS blob of a
/// signed program: a `<dict>` (optionally inside `<plist>`) under the kernel's
/// bounds, with unique keys in every dictionary.
pub fn validate(xml: &[u8]) -> Result<(), String> {
    if xml.is_empty() {
        return Err(String::from("entitlements: the plist is empty"));
    }
    if BLOB_HEADER + xml.len() > MAX_BLOB {
        return Err(format!(
            "entitlements: the plist is {} bytes; the kernel limit including the {BLOB_HEADER}-byte header is {MAX_BLOB}",
            xml.len()
        ));
    }
    let mut parser = Parser {
        text: xml,
        pos: 0,
        depth: 0,
        keys: 0,
        nodes: 0,
    };
    parser
        .document()
        .map_err(|why| format!("entitlements: the kernel would refuse this plist: {why}"))
}

struct Parser<'a> {
    text: &'a [u8],
    pos: usize,
    depth: usize,
    keys: usize,
    nodes: usize,
}

impl<'a> Parser<'a> {
    fn rest(&self) -> &'a [u8] {
        &self.text[self.pos..]
    }

    fn starts(&self, text: &str) -> bool {
        self.rest().starts_with(text.as_bytes())
    }

    fn skip_space(&mut self) -> Result<(), String> {
        loop {
            while self.pos < self.text.len() && self.text[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            if !self.starts("<!--") {
                return Ok(());
            }
            self.pos += 4;
            match self.rest().windows(3).position(|w| w == b"-->") {
                Some(at) => self.pos += at + 3,
                None => return Err(String::from("unterminated comment")),
            }
        }
    }

    fn name_char(c: u8) -> bool {
        c.is_ascii_alphanumeric() || c == b'_' || c == b'-' || c == b'.'
    }

    /// Reads `<name ...>` or `<name/>` and returns the name and whether it is empty.
    fn open_tag(&mut self) -> Result<(String, bool), String> {
        if !self.starts("<") {
            return Err(String::from("expected an element"));
        }
        self.pos += 1;
        let start = self.pos;
        while self.pos < self.text.len() && Self::name_char(self.text[self.pos]) {
            self.pos += 1;
        }
        if self.pos == start {
            return Err(String::from("an element has an empty name"));
        }
        let name = String::from_utf8_lossy(&self.text[start..self.pos]).into_owned();
        loop {
            while self.pos < self.text.len() && self.text[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            if self.rest().starts_with(b">") {
                self.pos += 1;
                return Ok((name, false));
            }
            if self.rest().starts_with(b"/>") {
                self.pos += 2;
                return Ok((name, true));
            }
            // An attribute such as plist's version="1.0"; its value carries no '<'.
            if self.pos >= self.text.len() || !Self::name_char(self.text[self.pos]) {
                return Err(format!("element <{name}> is not closed properly"));
            }
            while self.pos < self.text.len() && Self::name_char(self.text[self.pos]) {
                self.pos += 1;
            }
            while self.pos < self.text.len() && self.text[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            if !self.rest().starts_with(b"=") {
                return Err(format!("element <{name}> has a malformed attribute"));
            }
            self.pos += 1;
            while self.pos < self.text.len() && self.text[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            let quote = *self
                .rest()
                .first()
                .ok_or_else(|| format!("element <{name}> has a malformed attribute"))?;
            if quote != b'"' && quote != b'\'' {
                return Err(format!("element <{name}> has a malformed attribute"));
            }
            self.pos += 1;
            match self.rest().iter().position(|&c| c == quote || c == b'<') {
                Some(at) if self.text[self.pos + at] == quote => self.pos += at + 1,
                _ => return Err(format!("element <{name}> has an unterminated attribute")),
            }
        }
    }

    fn close_tag(&mut self, name: &str) -> Result<(), String> {
        if !self.starts("</") {
            return Err(format!("missing </{name}>"));
        }
        self.pos += 2;
        if !self.rest().starts_with(name.as_bytes()) {
            return Err(format!("expected </{name}>"));
        }
        self.pos += name.len();
        while self.pos < self.text.len() && self.text[self.pos].is_ascii_whitespace() {
            self.pos += 1;
        }
        if !self.rest().starts_with(b">") {
            return Err(format!("expected </{name}>"));
        }
        self.pos += 1;
        Ok(())
    }

    fn xml_char(cp: u32) -> bool {
        cp == 0x9
            || cp == 0xa
            || cp == 0xd
            || (0x20..=0xd7ff).contains(&cp)
            || (0xe000..=0xfffd).contains(&cp)
            || (0x10000..=0x10ffff).contains(&cp)
    }

    fn decode_unit(&mut self) -> Result<Vec<u8>, String> {
        let c = *self
            .rest()
            .first()
            .ok_or_else(|| String::from("text ends without a closing tag"))?;
        if c != b'&' {
            if (c < 0x20 && c != b'\t' && c != b'\n' && c != b'\r') || c == 0x7f || c == b'<' {
                return Err(String::from("invalid character in text"));
            }
            self.pos += 1;
            return Ok(vec![c]);
        }
        let rest = self.rest();
        let mut end = 1;
        while end < rest.len()
            && end <= 12
            && rest[end] != b';'
            && rest[end] != b'<'
            && rest[end] != b'&'
        {
            end += 1;
        }
        if end >= rest.len() || rest[end] != b';' || end == 1 {
            return Err(String::from("malformed entity reference"));
        }
        let body = &rest[1..end];
        let out: Vec<u8> = match body {
            b"amp" => vec![b'&'],
            b"lt" => vec![b'<'],
            b"gt" => vec![b'>'],
            b"quot" => vec![b'"'],
            b"apos" => vec![b'\''],
            _ if body[0] == b'#' => {
                let (digits, radix) = if body.len() > 1 && (body[1] == b'x' || body[1] == b'X') {
                    (&body[2..], 16)
                } else {
                    (&body[1..], 10)
                };
                if digits.is_empty() {
                    return Err(String::from("malformed character reference"));
                }
                let mut cp: u32 = 0;
                for &d in digits {
                    let v = (d as char)
                        .to_digit(radix)
                        .ok_or_else(|| String::from("malformed character reference"))?;
                    if cp > 0x10ffff {
                        return Err(String::from("character reference out of range"));
                    }
                    cp = cp * radix + v;
                }
                if cp > 0x10ffff || !Self::xml_char(cp) {
                    return Err(String::from("character reference out of range"));
                }
                match char::from_u32(cp) {
                    Some(ch) => ch.to_string().into_bytes(),
                    None => return Err(String::from("character reference out of range")),
                }
            }
            _ => return Err(String::from("unknown entity reference")),
        };
        self.pos += end + 1;
        Ok(out)
    }

    fn allowed(charset: Charset, c: u8) -> bool {
        match charset {
            Charset::Plain => true,
            Charset::Real => c.is_ascii_digit() || matches!(c, b'+' | b'-' | b'.' | b'e' | b'E'),
            Charset::Date => {
                c.is_ascii_digit() || matches!(c, b'-' | b':' | b'.' | b'T' | b'Z' | b'+')
            }
            Charset::Base64 => {
                c.is_ascii_alphanumeric()
                    || matches!(c, b'+' | b'/' | b'=')
                    || c.is_ascii_whitespace()
            }
        }
    }

    fn read_text(&mut self, charset: Charset) -> Result<Vec<u8>, String> {
        let mut out = Vec::new();
        while self.pos < self.text.len() && self.text[self.pos] != b'<' {
            let unit = self.decode_unit()?;
            for byte in unit {
                if !Self::allowed(charset, byte) {
                    return Err(String::from("unexpected character in a value"));
                }
                if out.len() >= MAX_TEXT {
                    return Err(format!("text is longer than {MAX_TEXT} bytes"));
                }
                out.push(byte);
            }
        }
        if self.pos >= self.text.len() {
            return Err(String::from("text ends without a closing tag"));
        }
        Ok(out)
    }

    fn document(&mut self) -> Result<(), String> {
        self.skip_space()?;
        if self.starts("<?") {
            self.pos += 2;
            match self.rest().windows(2).position(|w| w == b"?>") {
                Some(at) => self.pos += at + 2,
                None => return Err(String::from("unterminated declaration")),
            }
            self.skip_space()?;
        }
        if self.starts("<!DOCTYPE") {
            self.pos += 9;
            let mut quote = 0u8;
            let mut closed = false;
            while self.pos < self.text.len() {
                let c = self.text[self.pos];
                self.pos += 1;
                if quote != 0 {
                    if c == quote {
                        quote = 0;
                    }
                } else if c == b'"' || c == b'\'' {
                    quote = c;
                } else if c == b'[' || c == b'<' {
                    return Err(String::from("DOCTYPE internal subset is refused"));
                } else if c == b'>' {
                    closed = true;
                    break;
                }
            }
            if !closed {
                return Err(String::from("unterminated DOCTYPE"));
            }
            self.skip_space()?;
        }
        let mut wrapped = false;
        if self.starts("<plist") {
            let (name, self_close) = self.open_tag()?;
            if name != "plist" || self_close {
                return Err(String::from("<plist> is not opened properly"));
            }
            self.skip_space()?;
            wrapped = true;
        }
        self.root_dict()?;
        if wrapped {
            self.skip_space()?;
            self.close_tag("plist")?;
        }
        self.skip_space()?;
        if self.pos != self.text.len() {
            return Err(String::from("trailing content after the root dictionary"));
        }
        Ok(())
    }

    fn root_dict(&mut self) -> Result<(), String> {
        self.nodes += 1;
        if self.nodes > MAX_NODES {
            return Err(format!("more than {MAX_NODES} elements"));
        }
        let (name, self_close) = self.open_tag()?;
        if name != "dict" {
            return Err(String::from("the root of the plist must be a <dict>"));
        }
        if self_close {
            return Ok(());
        }
        self.enter()?;
        let result: Result<(), String> = self.dict_body(true);
        self.depth -= 1;
        result?;
        self.close_tag("dict")
    }

    fn enter(&mut self) -> Result<(), String> {
        if self.depth >= MAX_DEPTH {
            return Err(format!("nesting is deeper than {MAX_DEPTH} levels"));
        }
        self.depth += 1;
        Ok(())
    }

    fn dict_body(&mut self, _top: bool) -> Result<(), String> {
        let mut seen: HashSet<Vec<u8>> = HashSet::new();
        loop {
            self.skip_space()?;
            if self.starts("</") {
                return Ok(());
            }
            if self.pos >= self.text.len() {
                return Err(String::from("a dictionary is not closed"));
            }
            if self.keys >= MAX_KEYS {
                return Err(format!("more than {MAX_KEYS} keys"));
            }
            let (name, self_close) = self.open_tag()?;
            if name != "key" || self_close {
                return Err(String::from("expected <key> in a dictionary"));
            }
            let key = self.read_text(Charset::Plain)?;
            if key.is_empty() {
                return Err(String::from("a dictionary key is empty"));
            }
            self.close_tag("key")?;
            self.keys += 1;
            if !seen.insert(key) {
                return Err(String::from("a dictionary has a duplicate key"));
            }
            self.skip_space()?;
            self.value()?;
        }
    }

    fn boolean(&mut self, name: &str, self_close: bool) -> Result<(), String> {
        if !self_close {
            let text = self.read_text(Charset::Plain)?;
            if !text.is_empty() {
                return Err(format!("<{name}> must be empty or self-closing"));
            }
            self.close_tag(name)?;
        }
        Ok(())
    }

    fn value(&mut self) -> Result<(), String> {
        self.nodes += 1;
        if self.nodes > MAX_NODES {
            return Err(format!("more than {MAX_NODES} elements"));
        }
        if self.pos >= self.text.len() {
            return Err(String::from("a key has no value"));
        }
        let (name, self_close) = self.open_tag()?;
        match name.as_str() {
            "true" | "false" => self.boolean(&name, self_close),
            "string" => {
                if self_close {
                    Ok(())
                } else {
                    let _ = self.read_text(Charset::Plain)?;
                    self.close_tag("string")
                }
            }
            "dict" => {
                if self_close {
                    return Ok(());
                }
                self.enter()?;
                let result: Result<(), String> = self.dict_body(false);
                self.depth -= 1;
                result?;
                self.close_tag("dict")
            }
            "array" => {
                if self_close {
                    return Ok(());
                }
                self.enter()?;
                let result: Result<(), String> = (|| -> Result<(), String> {
                    loop {
                        self.skip_space()?;
                        if self.starts("</") {
                            return Ok(());
                        }
                        self.value()?;
                    }
                })();
                self.depth -= 1;
                result?;
                self.close_tag("array")
            }
            "data" => {
                if self_close {
                    Ok(())
                } else {
                    let _ = self.read_text(Charset::Base64)?;
                    self.close_tag("data")
                }
            }
            "date" => {
                if self_close || self.read_text(Charset::Date)?.is_empty() {
                    return Err(String::from("<date> must have a value"));
                }
                self.close_tag("date")
            }
            "real" => {
                if self_close || self.read_text(Charset::Real)?.is_empty() {
                    return Err(String::from("<real> must have a value"));
                }
                self.close_tag("real")
            }
            "integer" => {
                if self_close {
                    return Err(String::from("<integer> must have a value"));
                }
                let text = self.read_text(Charset::Plain)?;
                if text.is_empty() || text.len() > MAX_INTEGER {
                    return Err(String::from("<integer> is empty or too long"));
                }
                let digits = if text[0] == b'-' {
                    &text[1..]
                } else {
                    &text[..]
                };
                if digits.is_empty() || !digits.iter().all(|c| c.is_ascii_digit()) {
                    return Err(String::from("<integer> is not a decimal integer"));
                }
                self.close_tag("integer")
            }
            other => Err(format!("unknown element <{other}>")),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const DOC: &str = r#"<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><!-- c --><dict>
<key>com.apple.private.true</key><true/>
<key>empty.array</key><array/>
<key>empty.dict</key><dict/>
<key>empty.string</key><string/>
<key>long.true</key><true></true>
<key>long.false</key><false></false>
<key>data</key><data>AAEC+w==</data>
<key>real</key><real>-1.5e3</real>
<key>date</key><date>2026-01-02T03:04:05Z</date>
<key>int</key><integer>-42</integer>
<key>text</key><string>fish &amp; chips &lt;x&gt; &#65;&#x42;</string>
</dict></plist>
"#;

    #[test]
    fn valid_plists_are_accepted() {
        assert!(validate(DOC.as_bytes()).is_ok());
        assert!(validate(b"<dict/>").is_ok());
        assert!(validate(b"<dict></dict>").is_ok());
        assert!(validate(b"<dict><key>a</key><string/></dict>").is_ok());
    }

    #[test]
    fn invalid_plists_are_refused() {
        assert!(validate(b"").is_err());
        assert!(validate(b"<array/>").is_err());
        assert!(validate(b"<dict><key>a</key><true/><key>a</key><false/></dict>").is_err());
        assert!(validate(b"<dict><key>a</key><bogus/></dict>").is_err());
        assert!(validate(b"<dict><key>a</key><string>&nope;</string></dict>").is_err());
        assert!(validate(b"<dict><key>a</key><data>***</data></dict>").is_err());
        assert!(validate(b"<dict><key>a</key><true</dict>").is_err());
        assert!(validate(b"<dict><key>a</key><true/></dict> trailing").is_err());
        assert!(validate(b"<!DOCTYPE plist [ <!ENTITY x \"y\"> ]><dict></dict>").is_err());
    }

    #[test]
    fn limits_match_the_kernel() {
        let mut deep = String::from("<dict><key>a</key>");
        for _ in 0..15 {
            deep.push_str("<array>");
        }
        deep.push_str("<true/>");
        for _ in 0..15 {
            deep.push_str("</array>");
        }
        deep.push_str("</dict>");
        assert!(validate(deep.as_bytes()).is_ok(), "nesting 16 accepted");
        let mut deeper = String::from("<dict><key>a</key><array>");
        for _ in 0..15 {
            deeper.push_str("<array>");
        }
        deeper.push_str("<true/>");
        for _ in 0..16 {
            deeper.push_str("</array>");
        }
        deeper.push_str("</dict>");
        assert!(validate(deeper.as_bytes()).is_err(), "nesting 17 refused");

        let mut many = String::from("<dict>");
        for i in 0..MAX_KEYS {
            many.push_str(&format!("<key>k{i}</key><true/>"));
        }
        many.push_str("</dict>");
        assert!(validate(many.as_bytes()).is_ok(), "256 keys accepted");
        many.insert_str(many.len() - 7, "<key>extra</key><true/>");
        assert!(validate(many.as_bytes()).is_err(), "257 keys refused");

        let mut big = String::from("<dict><key>a</key><string>");
        big.push_str(&"x".repeat(MAX_TEXT));
        big.push_str("</string></dict>");
        assert!(
            validate(big.as_bytes()).is_ok(),
            "1024 bytes of text accepted"
        );
        big = String::from("<dict><key>a</key><string>");
        big.push_str(&"x".repeat(MAX_TEXT + 1));
        big.push_str("</string></dict>");
        assert!(
            validate(big.as_bytes()).is_err(),
            "1025 bytes of text refused"
        );

        let mut huge = String::from("<dict><key>a</key><string>");
        huge.push_str(&"x".repeat(MAX_BLOB));
        huge.push_str("</string></dict>");
        assert!(
            validate(huge.as_bytes()).is_err(),
            "blob over 16 KiB refused"
        );
    }
}
