// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! Property lists in the two forms xnu and kext bundles use: XML (plist 1.0)
//! and binary (`bplist00`). Only plain values are supported; nothing is
//! interpreted while parsing.

use std::fmt::Write as _;

#[derive(Clone, Debug, PartialEq)]
pub enum Plist {
    Dict(Vec<(String, Plist)>),
    Array(Vec<Plist>),
    String(String),
    Integer(u64),
    HexInteger(u64),
    Data(Vec<u8>),
    Bool(bool),
    Real(String),
    Date(String),
}

impl Plist {
    pub fn as_dict(&self) -> Option<&[(String, Plist)]> {
        match self {
            Plist::Dict(items) => Some(items),
            _ => None,
        }
    }

    pub fn as_dict_mut(&mut self) -> Option<&mut Vec<(String, Plist)>> {
        match self {
            Plist::Dict(items) => Some(items),
            _ => None,
        }
    }

    pub fn as_array(&self) -> Option<&[Plist]> {
        match self {
            Plist::Array(items) => Some(items),
            _ => None,
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Plist::String(value) => Some(value),
            _ => None,
        }
    }

    #[allow(dead_code)]
    pub fn as_u64(&self) -> Option<u64> {
        match self {
            Plist::Integer(value) | Plist::HexInteger(value) => Some(*value),
            _ => None,
        }
    }

    #[allow(dead_code)]
    pub fn as_data(&self) -> Option<&[u8]> {
        match self {
            Plist::Data(value) => Some(value),
            _ => None,
        }
    }

    pub fn get(&self, key: &str) -> Option<&Plist> {
        self.as_dict()?
            .iter()
            .find(|(name, _)| name == key)
            .map(|(_, value)| value)
    }

    pub fn get_str(&self, key: &str) -> Option<&str> {
        self.get(key)?.as_str()
    }

    #[allow(dead_code)]
    pub fn get_u64(&self, key: &str) -> Option<u64> {
        self.get(key)?.as_u64()
    }

    pub fn insert(&mut self, key: &str, value: Plist) {
        if let Some(items) = self.as_dict_mut() {
            if let Some((_, slot)) = items.iter_mut().find(|(name, _)| name == key) {
                *slot = value;
            } else {
                items.push((key.to_string(), value));
            }
        }
    }

    pub fn parse(data: &[u8]) -> Result<Plist, String> {
        if data.starts_with(b"bplist00") {
            parse_binary(data)
        } else {
            parse_xml(data)
        }
    }

    pub fn to_xml(&self) -> String {
        let mut out = String::new();
        out.push_str("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        out.push_str("<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" ");
        out.push_str("\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n");
        out.push_str("<plist version=\"1.0\">\n");
        write_xml(&mut out, self, 0);
        out.push_str("</plist>\n");
        out
    }
}

fn escape_text(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    for ch in value.chars() {
        match ch {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            _ => out.push(ch),
        }
    }
    out
}

fn indent(out: &mut String, depth: usize) {
    for _ in 0..depth {
        out.push('\t');
    }
}

fn write_xml(out: &mut String, value: &Plist, depth: usize) {
    indent(out, depth);
    match value {
        Plist::Dict(items) => {
            if items.is_empty() {
                out.push_str("<dict/>\n");
                return;
            }
            out.push_str("<dict>\n");
            for (key, item) in items {
                indent(out, depth + 1);
                let _ = writeln!(out, "<key>{}</key>", escape_text(key));
                write_xml(out, item, depth + 1);
            }
            indent(out, depth);
            out.push_str("</dict>\n");
        }
        Plist::Array(items) => {
            if items.is_empty() {
                out.push_str("<array/>\n");
                return;
            }
            out.push_str("<array>\n");
            for item in items {
                write_xml(out, item, depth + 1);
            }
            indent(out, depth);
            out.push_str("</array>\n");
        }
        Plist::String(text) => {
            let _ = writeln!(out, "<string>{}</string>", escape_text(text));
        }
        Plist::Integer(number) => {
            let _ = writeln!(out, "<integer>{number}</integer>");
        }
        Plist::HexInteger(number) => {
            let _ = writeln!(out, "<integer size=\"64\">0x{number:016x}</integer>");
        }
        Plist::Data(bytes) => {
            let _ = writeln!(out, "<data>{}</data>", base64_encode(bytes));
        }
        Plist::Bool(true) => out.push_str("<true/>\n"),
        Plist::Bool(false) => out.push_str("<false/>\n"),
        Plist::Real(number) => {
            let _ = writeln!(out, "<real>{number}</real>");
        }
        Plist::Date(date) => {
            let _ = writeln!(out, "<date>{date}</date>");
        }
    }
}

#[derive(Clone, Debug)]
enum Event {
    Start(String),
    Empty(String),
    End(String),
    Text(String),
}

fn tokenize_xml(data: &[u8]) -> Result<Vec<Event>, String> {
    let text = std::str::from_utf8(data).map_err(|_| "plist: XML is not UTF-8".to_string())?;
    let bytes = text.as_bytes();
    let mut events = Vec::new();
    let mut index = 0usize;
    while index < bytes.len() {
        if bytes[index] != b'<' {
            let start = index;
            while index < bytes.len() && bytes[index] != b'<' {
                index += 1;
            }
            events.push(Event::Text(text[start..index].to_string()));
            continue;
        }
        if text[index..].starts_with("<!--") {
            let end = text[index + 4..]
                .find("-->")
                .ok_or_else(|| "plist: unterminated XML comment".to_string())?;
            index += 4 + end + 3;
            continue;
        }
        if text[index..].starts_with("<?") {
            let end = text[index + 2..]
                .find("?>")
                .ok_or_else(|| "plist: unterminated XML declaration".to_string())?;
            index += 2 + end + 2;
            continue;
        }
        if text[index..].starts_with("<![CDATA[") {
            let end = text[index + 9..]
                .find("]]>")
                .ok_or_else(|| "plist: unterminated CDATA".to_string())?;
            events.push(Event::Text(text[index + 9..index + 9 + end].to_string()));
            index += 9 + end + 3;
            continue;
        }
        if text[index..].starts_with("<!") {
            let mut depth = 0i32;
            index += 2;
            while index < bytes.len() {
                match bytes[index] {
                    b'[' => depth += 1,
                    b']' => depth -= 1,
                    b'>' if depth <= 0 => {
                        index += 1;
                        break;
                    }
                    _ => {}
                }
                index += 1;
            }
            continue;
        }
        let close = text[index..]
            .find('>')
            .ok_or_else(|| "plist: unterminated XML tag".to_string())?;
        let tag_end = index + close;
        let inner = text[index + 1..tag_end].trim();
        index = tag_end + 1;
        if let Some(name) = inner.strip_prefix('/') {
            events.push(Event::End(name.trim().to_string()));
        } else if let Some(name) = inner.strip_suffix('/') {
            let name = name.split_whitespace().next().unwrap_or("").to_string();
            events.push(Event::Empty(name));
        } else {
            let name = inner.split_whitespace().next().unwrap_or("").to_string();
            events.push(Event::Start(name));
        }
    }
    Ok(events)
}

fn decode_entities(text: &str) -> Result<String, String> {
    if !text.contains('&') {
        return Ok(text.to_string());
    }
    let mut out = String::new();
    let mut rest = text;
    while let Some(pos) = rest.find('&') {
        out.push_str(&rest[..pos]);
        let semi = rest[pos..]
            .find(';')
            .ok_or_else(|| "plist: unterminated XML entity".to_string())?;
        let name = &rest[pos + 1..pos + semi];
        match name {
            "lt" => out.push('<'),
            "gt" => out.push('>'),
            "amp" => out.push('&'),
            "quot" => out.push('"'),
            "apos" => out.push('\''),
            _ if name.starts_with("#x") || name.starts_with("#X") => {
                let code = u32::from_str_radix(&name[2..], 16)
                    .map_err(|_| format!("plist: bad character reference &{name};"))?;
                out.push(
                    char::from_u32(code)
                        .ok_or_else(|| format!("plist: bad character reference &{name};"))?,
                );
            }
            _ if name.starts_with('#') => {
                let code = name[1..]
                    .parse::<u32>()
                    .map_err(|_| format!("plist: bad character reference &{name};"))?;
                out.push(
                    char::from_u32(code)
                        .ok_or_else(|| format!("plist: bad character reference &{name};"))?,
                );
            }
            _ => return Err(format!("plist: unknown XML entity &{name};")),
        }
        rest = &rest[pos + semi + 1..];
    }
    out.push_str(rest);
    Ok(out)
}

struct XmlCursor {
    events: Vec<Event>,
    pos: usize,
}

impl XmlCursor {
    fn next(&mut self) -> Option<Event> {
        let event = self.events.get(self.pos).cloned();
        if event.is_some() {
            self.pos += 1;
        }
        event
    }

    fn skip_text(&mut self) {
        while matches!(self.events.get(self.pos), Some(Event::Text(text)) if text.trim().is_empty())
        {
            self.pos += 1;
        }
    }

    fn text_until_end(&mut self, tag: &str) -> Result<String, String> {
        let mut text = String::new();
        loop {
            match self.next() {
                Some(Event::Text(chunk)) => text.push_str(&chunk),
                Some(Event::End(name)) if name == tag => break,
                Some(Event::Empty(_)) => {}
                _ => return Err(format!("plist: <{tag}> is not closed")),
            }
        }
        decode_entities(&text)
    }

    fn value(&mut self, depth: usize) -> Result<Plist, String> {
        if depth > 128 {
            return Err("plist: XML nesting is too deep".to_string());
        }
        self.skip_text();
        match self.next() {
            Some(Event::Start(name)) => match name.as_str() {
                "dict" => self.dict(depth),
                "array" => self.array(depth),
                "string" => self.text_until_end("string").map(Plist::String),
                "data" => {
                    let text = self.text_until_end("data")?;
                    base64_decode(&text).map(Plist::Data)
                }
                "integer" => {
                    let text = self.text_until_end("integer")?.trim().to_string();
                    let value = if let Some(hex) =
                        text.strip_prefix("0x").or_else(|| text.strip_prefix("0X"))
                    {
                        u64::from_str_radix(hex, 16)
                    } else {
                        text.parse::<u64>()
                    }
                    .map_err(|_| format!("plist: bad integer '{text}'"))?;
                    Ok(Plist::Integer(value))
                }
                "true" => self.text_until_end("true").map(|_| Plist::Bool(true)),
                "false" => self.text_until_end("false").map(|_| Plist::Bool(false)),
                "real" => self
                    .text_until_end("real")
                    .map(|text| Plist::Real(text.trim().to_string())),
                "date" => self
                    .text_until_end("date")
                    .map(|text| Plist::Date(text.trim().to_string())),
                other => Err(format!("plist: unknown XML element <{other}>")),
            },
            Some(Event::Empty(name)) => match name.as_str() {
                "dict" => Ok(Plist::Dict(Vec::new())),
                "array" => Ok(Plist::Array(Vec::new())),
                "string" => Ok(Plist::String(String::new())),
                "data" => Ok(Plist::Data(Vec::new())),
                "true" => Ok(Plist::Bool(true)),
                "false" => Ok(Plist::Bool(false)),
                _ => Err(format!("plist: unknown empty element <{name}/>")),
            },
            other => Err(format!("plist: expected a value, found {other:?}")),
        }
    }

    fn dict(&mut self, depth: usize) -> Result<Plist, String> {
        let mut items = Vec::new();
        loop {
            self.skip_text();
            match self.next() {
                Some(Event::End(name)) if name == "dict" => break,
                Some(Event::Start(name)) if name == "key" => {
                    let key = self.text_until_end("key")?;
                    let value = self.value(depth + 1)?;
                    items.push((key, value));
                }
                Some(Event::Empty(name)) if name == "key" => {
                    let value = self.value(depth + 1)?;
                    items.push((String::new(), value));
                }
                other => return Err(format!("plist: expected <key> in dict, found {other:?}")),
            }
        }
        Ok(Plist::Dict(items))
    }

    fn array(&mut self, depth: usize) -> Result<Plist, String> {
        let mut items = Vec::new();
        loop {
            self.skip_text();
            match self.events.get(self.pos) {
                Some(Event::End(name)) if name == "array" => {
                    self.pos += 1;
                    break;
                }
                None => return Err("plist: <array> is not closed".to_string()),
                _ => items.push(self.value(depth + 1)?),
            }
        }
        Ok(Plist::Array(items))
    }
}

fn parse_xml(data: &[u8]) -> Result<Plist, String> {
    let events = tokenize_xml(data)?;
    let mut cursor = XmlCursor { events, pos: 0 };
    cursor.skip_text();
    match cursor.next() {
        Some(Event::Start(name)) if name == "plist" => {}
        other => return Err(format!("plist: expected <plist>, found {other:?}")),
    }
    let value = cursor.value(0)?;
    cursor.skip_text();
    match cursor.next() {
        Some(Event::End(name)) if name == "plist" => Ok(value),
        other => Err(format!("plist: expected </plist>, found {other:?}")),
    }
}

fn base64_decode(text: &str) -> Result<Vec<u8>, String> {
    let table = |byte: u8| -> Option<u8> {
        match byte {
            b'A'..=b'Z' => Some(byte - b'A'),
            b'a'..=b'z' => Some(byte - b'a' + 26),
            b'0'..=b'9' => Some(byte - b'0' + 52),
            b'+' => Some(62),
            b'/' => Some(63),
            _ => None,
        }
    };
    let mut out = Vec::new();
    let mut accumulator = 0u32;
    let mut bits = 0u32;
    for byte in text.bytes() {
        if byte.is_ascii_whitespace() {
            continue;
        }
        if byte == b'=' {
            break;
        }
        let value = table(byte).ok_or_else(|| "plist: bad base64 data".to_string())?;
        accumulator = (accumulator << 6) | value as u32;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push(((accumulator >> bits) & 0xff) as u8);
        }
    }
    Ok(out)
}

fn base64_encode(data: &[u8]) -> String {
    const ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::new();
    for chunk in data.chunks(3) {
        let b0 = chunk[0] as u32;
        let b1 = chunk.get(1).copied().unwrap_or(0) as u32;
        let b2 = chunk.get(2).copied().unwrap_or(0) as u32;
        let triple = (b0 << 16) | (b1 << 8) | b2;
        out.push(ALPHABET[((triple >> 18) & 63) as usize] as char);
        out.push(ALPHABET[((triple >> 12) & 63) as usize] as char);
        if chunk.len() > 1 {
            out.push(ALPHABET[((triple >> 6) & 63) as usize] as char);
        } else {
            out.push('=');
        }
        if chunk.len() > 2 {
            out.push(ALPHABET[(triple & 63) as usize] as char);
        } else {
            out.push('=');
        }
    }
    out
}

fn be_uint(data: &[u8]) -> u64 {
    data.iter()
        .fold(0u64, |acc, byte| (acc << 8) | *byte as u64)
}

fn read_length(data: &[u8], low: u8, pos: &mut usize) -> Result<usize, String> {
    if low != 0xf {
        return Ok(low as usize);
    }
    let int_marker = *pos;
    if int_marker >= data.len() || data[int_marker] & 0xf0 != 0x10 {
        return Err("plist: binary length is not an integer".to_string());
    }
    let width = 1usize << (data[int_marker] & 0xf);
    if width > 8 || int_marker + 1 + width > data.len() {
        return Err("plist: binary length is truncated".to_string());
    }
    *pos = int_marker + 1 + width;
    let value = be_uint(&data[int_marker + 1..int_marker + 1 + width]);
    usize::try_from(value).map_err(|_| "plist: binary length is too large".to_string())
}

fn parse_binary(data: &[u8]) -> Result<Plist, String> {
    if data.len() < 8 + 32 || !data.starts_with(b"bplist00") {
        return Err("plist: not a binary plist".to_string());
    }
    let trailer = &data[data.len() - 32..];
    let offset_size = trailer[6] as usize;
    let ref_size = trailer[7] as usize;
    let num_objects = be_uint(&trailer[8..16]) as usize;
    let top_object = be_uint(&trailer[16..24]) as usize;
    let offset_table = be_uint(&trailer[24..32]) as usize;
    if offset_size == 0 || offset_size > 8 || ref_size == 0 || ref_size > 8 {
        return Err("plist: unsupported binary plist field sizes".to_string());
    }
    if num_objects == 0 || top_object >= num_objects {
        return Err("plist: binary plist has no root object".to_string());
    }
    let table_end = offset_table
        .checked_add(num_objects * offset_size)
        .ok_or_else(|| "plist: binary offset table overflows".to_string())?;
    if table_end > data.len() - 32 {
        return Err("plist: binary offset table runs past the file".to_string());
    }
    let object_offset = |index: usize| -> Result<usize, String> {
        if index >= num_objects {
            return Err("plist: binary object reference out of range".to_string());
        }
        let start = offset_table + index * offset_size;
        let offset = be_uint(&data[start..start + offset_size]) as usize;
        if offset >= data.len() - 32 {
            return Err("plist: binary object offset out of range".to_string());
        }
        Ok(offset)
    };
    fn object_ref(data: &[u8], pos: usize, ref_size: usize) -> Result<usize, String> {
        if pos + ref_size > data.len() {
            return Err("plist: binary object reference is truncated".to_string());
        }
        Ok(be_uint(&data[pos..pos + ref_size]) as usize)
    }
    fn parse_object(
        data: &[u8],
        index: usize,
        _offset_size: usize,
        ref_size: usize,
        object_offset: &dyn Fn(usize) -> Result<usize, String>,
        depth: usize,
    ) -> Result<Plist, String> {
        if depth > 128 {
            return Err("plist: binary plist nesting is too deep".to_string());
        }
        let marker = object_offset(index)?;
        let tag = data[marker] & 0xf0;
        let low = data[marker] & 0x0f;
        match tag {
            0x00 => match low {
                0x08 => Ok(Plist::Bool(false)),
                0x09 => Ok(Plist::Bool(true)),
                0x00 => Ok(Plist::String(String::new())),
                _ => Err(format!("plist: unsupported binary singleton 0x{low:x}")),
            },
            0x10 => {
                let width = 1usize << low;
                if width > 8 || marker + 1 + width > data.len() {
                    return Err("plist: binary integer is truncated".to_string());
                }
                Ok(Plist::Integer(be_uint(
                    &data[marker + 1..marker + 1 + width],
                )))
            }
            0x20 => {
                let width = 1usize << low;
                if width > 8 || marker + 1 + width > data.len() {
                    return Err("plist: binary real is truncated".to_string());
                }
                let bytes = &data[marker + 1..marker + 1 + width];
                let text = match width {
                    4 => {
                        let value = f32::from_bits(be_uint(bytes) as u32);
                        format!("{value}")
                    }
                    8 => {
                        let value = f64::from_bits(be_uint(bytes));
                        format!("{value}")
                    }
                    _ => return Err("plist: unsupported binary real width".to_string()),
                };
                Ok(Plist::Real(text))
            }
            0x30 => Ok(Plist::Date(String::new())),
            0x40 | 0x50 | 0x60 | 0x70 => {
                let mut pos = marker + 1;
                let length = read_length(data, low, &mut pos)?;
                let width = match tag {
                    0x40 => 1usize,
                    0x50 => 1usize,
                    0x60 => 2usize,
                    _ => {
                        if low == 0x0f {
                            let width = 1usize << (data[marker] & 0xf);
                            let _ = width;
                        }
                        return Err(format!("plist: unsupported binary string tag 0x{tag:x}"));
                    }
                };
                let bytes_len = length
                    .checked_mul(width)
                    .ok_or_else(|| "plist: binary data length overflows".to_string())?;
                if pos + bytes_len > data.len() {
                    return Err("plist: binary data is truncated".to_string());
                }
                let slice = &data[pos..pos + bytes_len];
                match tag {
                    0x40 => Ok(Plist::Data(slice.to_vec())),
                    0x50 => Ok(Plist::String(
                        slice.iter().map(|byte| *byte as char).collect(),
                    )),
                    _ => {
                        let mut units = Vec::with_capacity(length);
                        for pair in slice.chunks(2) {
                            units.push(u16::from_be_bytes([pair[0], pair[1]]));
                        }
                        String::from_utf16(&units)
                            .map(Plist::String)
                            .map_err(|_| "plist: binary string is not UTF-16".to_string())
                    }
                }
            }
            0x80 => {
                let width = low as usize + 1;
                if marker + 1 + width > data.len() {
                    return Err("plist: binary UID is truncated".to_string());
                }
                Ok(Plist::Integer(be_uint(
                    &data[marker + 1..marker + 1 + width],
                )))
            }
            0xa0 | 0xb0 | 0xc0 => {
                let mut pos = marker + 1;
                let count = read_length(data, low, &mut pos)?;
                let mut items = Vec::with_capacity(count.min(1024));
                let mut cursor = pos;
                for _ in 0..count {
                    let child = object_ref(data, cursor, ref_size)?;
                    cursor += ref_size;
                    items.push(parse_object(
                        data,
                        child,
                        _offset_size,
                        ref_size,
                        object_offset,
                        depth + 1,
                    )?);
                }
                Ok(Plist::Array(items))
            }
            0xd0 => {
                let mut pos = marker + 1;
                let count = read_length(data, low, &mut pos)?;
                let mut items = Vec::with_capacity(count.min(256));
                let mut cursor = pos;
                let mut key_refs = Vec::with_capacity(count.min(256));
                for _ in 0..count {
                    key_refs.push(object_ref(data, cursor, ref_size)?);
                    cursor += ref_size;
                }
                for key_ref in key_refs {
                    let value_ref = object_ref(data, cursor, ref_size)?;
                    cursor += ref_size;
                    let key = match parse_object(
                        data,
                        key_ref,
                        _offset_size,
                        ref_size,
                        object_offset,
                        depth + 1,
                    )? {
                        Plist::String(text) => text,
                        _ => return Err("plist: binary dictionary key is not a string".to_string()),
                    };
                    let value = parse_object(
                        data,
                        value_ref,
                        _offset_size,
                        ref_size,
                        object_offset,
                        depth + 1,
                    )?;
                    items.push((key, value));
                }
                Ok(Plist::Dict(items))
            }
            _ => Err(format!("plist: unsupported binary object tag 0x{tag:x}")),
        }
    }
    parse_object(data, top_object, offset_size, ref_size, &object_offset, 0)
}

#[cfg(test)]
mod tests {
    use super::*;

    const SAMPLESET: &str = r#"<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleIdentifier</key>
    <string>com.apple.kpi.libkern</string>
    <key>CFBundleVersion</key>
    <string>8.0.0d0</string>
    <key>OSBundleCompatibleVersion</key>
    <string>8.0.0d0</string>
    <key>Symbols</key>
    <array>
        <dict>
            <key>SymbolName</key>
            <string>_OSAddAtomic</string>
        </dict>
        <dict>
            <key>SymbolName</key>
            <string>_alias</string>
            <key>AliasTarget</key>
            <string>_OSAddAtomic</string>
        </dict>
        <dict>
            <key>SymbolPrefix</key>
            <string>_OS</string>
        </dict>
    </array>
    <key>Count</key>
    <integer size="64">0x10</integer>
    <key>Blob</key>
    <data>AQID</data>
    <key>On</key>
    <true/>
</dict>
</plist>
"#;

    #[test]
    fn parses_xml_symbolsets() {
        let value = Plist::parse(SAMPLESET.as_bytes()).unwrap();
        assert_eq!(
            value.get_str("CFBundleIdentifier"),
            Some("com.apple.kpi.libkern")
        );
        assert_eq!(value.get_u64("Count"), Some(16));
        assert_eq!(value.get("Blob").unwrap().as_data(), Some(&[1u8, 2, 3][..]));
        let symbols = value.get("Symbols").unwrap().as_array().unwrap();
        assert_eq!(symbols.len(), 3);
        assert_eq!(symbols[1].get_str("AliasTarget"), Some("_OSAddAtomic"));
        assert_eq!(symbols[2].get_str("SymbolPrefix"), Some("_OS"));
        assert_eq!(value.get("On"), Some(&Plist::Bool(true)));
    }

    #[test]
    fn round_trips_xml() {
        let value = Plist::parse(SAMPLESET.as_bytes()).unwrap();
        let again = Plist::parse(value.to_xml().as_bytes()).unwrap();
        let normalized = Plist::Dict(
            value
                .as_dict()
                .unwrap()
                .iter()
                .map(|(key, item)| {
                    let item = if key == "Count" {
                        Plist::Integer(item.as_u64().unwrap())
                    } else {
                        item.clone()
                    };
                    (key.clone(), item)
                })
                .collect(),
        );
        assert_eq!(again, normalized);
    }

    #[test]
    fn parses_binary_plist() {
        // Produced by python3 plistlib: {"Name": "kc", "List": [1, true], "Blob": b"\x00\xff"}
        let data: [u8; 83] = [
            0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd3, 0x01, 0x02, 0x03, 0x04, 0x05,
            0x08, 0x54, 0x42, 0x6c, 0x6f, 0x62, 0x54, 0x4c, 0x69, 0x73, 0x74, 0x54, 0x4e, 0x61,
            0x6d, 0x65, 0x42, 0x00, 0xff, 0xa2, 0x06, 0x07, 0x10, 0x01, 0x09, 0x52, 0x6b, 0x63,
            0x08, 0x0f, 0x14, 0x19, 0x1e, 0x21, 0x24, 0x26, 0x27, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2a,
        ];
        let value = Plist::parse(&data).unwrap();
        assert_eq!(value.get_str("Name"), Some("kc"));
        assert_eq!(
            value.get("List").unwrap().as_array().unwrap(),
            &[Plist::Integer(1), Plist::Bool(true)]
        );
        assert_eq!(value.get("Blob").unwrap().as_data(), Some(&[0u8, 0xff][..]));
    }

    #[test]
    fn parses_binary_plist_long_strings() {
        // Produced by python3 plistlib: a kernel __LINKINFO,__symbolsets shape
        // where the strings are 15 bytes or longer (marker low nibble 0xf).
        let data: [u8; 142] = [
            0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd2, 0x01, 0x02, 0x03, 0x02, 0x5b,
            0x53, 0x79, 0x6d, 0x62, 0x6f, 0x6c, 0x73, 0x53, 0x65, 0x74, 0x73, 0x5f, 0x10, 0x15,
            0x57, 0x65, 0x61, 0x6b, 0x52, 0x65, 0x66, 0x46, 0x61, 0x6c, 0x6c, 0x62, 0x61, 0x63,
            0x6b, 0x53, 0x79, 0x6d, 0x62, 0x6f, 0x6c, 0xd2, 0x04, 0x05, 0x06, 0x07, 0x5f, 0x10,
            0x12, 0x43, 0x46, 0x42, 0x75, 0x6e, 0x64, 0x6c, 0x65, 0x49, 0x64, 0x65, 0x6e, 0x74,
            0x69, 0x66, 0x69, 0x65, 0x72, 0x55, 0x43, 0x6f, 0x75, 0x6e, 0x74, 0x5f, 0x10, 0x10,
            0x63, 0x6f, 0x6d, 0x2e, 0x61, 0x70, 0x70, 0x6c, 0x65, 0x2e, 0x6b, 0x65, 0x72, 0x6e,
            0x65, 0x6c, 0x10, 0x7b, 0x08, 0x0d, 0x19, 0x31, 0x36, 0x4b, 0x51, 0x64, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x66,
        ];
        let value = Plist::parse(&data).unwrap();
        assert_eq!(
            value.get_str("WeakRefFallbackSymbol"),
            Some("WeakRefFallbackSymbol")
        );
        let sets = value.get("SymbolsSets").unwrap();
        assert_eq!(sets.get_str("CFBundleIdentifier"), Some("com.apple.kernel"));
        assert_eq!(sets.get_u64("Count"), Some(123));
    }

    #[test]
    fn refuses_malformed_plists() {
        assert!(Plist::parse(b"<plist><dict><key>x</key></dict></plist>").is_err());
        assert!(Plist::parse(b"bplist00short").is_err());
        assert!(Plist::parse(b"<plist><integer>nope</integer></plist>").is_err());
        assert!(
            Plist::parse(b"<plist><dict><key>a</key><string>&bogus;</string></dict></plist>")
                .is_err()
        );
    }
}
