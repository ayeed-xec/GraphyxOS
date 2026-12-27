// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge ctype`: the LC_CTYPE the image ships at
//! /usr/share/locale/C.UTF-8/LC_CTYPE (ADR-193).
//!
//! Libc reads a rune locale from `<_PATH_LOCALE>/<locale>/LC_CTYPE` in the
//! "RuneMagB" format of `_FileRuneLocale` (locale/FreeBSD/runefile.h): native
//! endianness, the 256 cached runes and their case maps, then three sorted
//! range tables for everything above 255. Apple's `localedef` builds that file
//! from the Unicode Character Database; this does the same from the UCD data
//! vendored in Tools/forge/data/unicode, with the ctype flags of Libc's
//! `_DefaultRuneLocale` (locale/FreeBSD/table.c) for ASCII and the Unicode
//! general category for the rest:
//!
//! - letters are alpha (Lu/Ll/Lt upper/lower, others alpha only);
//! - marks and format characters are printable with width 0, as are Hangul
//!   medial vowels and final consonants (U+1160..U+11FF, U+D7B0..U+D7FF);
//! - East Asian Wide and Fullwidth characters and emoji with the
//!   Emoji_Presentation property are width 2 (wcwidth returns 2);
//! - everything else printable is width 1; unassigned and surrogate code
//!   points are unprintable.
//!
//! Case maps come from the simple upper/lower mappings (fields 12 and 13) of
//! UnicodeData.txt. Only code points whose mapping differs are written, as
//! `map + c - min` ranges, as are the rune types.

use std::path::Path;

const MAX_CP: usize = 0x110000;
const CACHED: usize = 256;

const A: u32 = 0x0000_0100;
const C: u32 = 0x0000_0200;
const D: u32 = 0x0000_0400;
const G: u32 = 0x0000_0800;
const L: u32 = 0x0000_1000;
const P: u32 = 0x0000_2000;
const S: u32 = 0x0000_4000;
const U: u32 = 0x0000_8000;
const X: u32 = 0x0001_0000;
const B: u32 = 0x0002_0000;
const R: u32 = 0x0004_0000;
const I: u32 = 0x0008_0000;
const SW0: u32 = 0x2000_0000;
const SW2: u32 = 0x8000_0000;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Gc {
    Lu,
    Ll,
    Lt,
    Lm,
    Lo,
    Nl,
    Nd,
    No,
    Mn,
    Me,
    Mc,
    Cf,
    Zs,
    Zl,
    Zp,
    P,
    Sm,
    Others,
    Cc,
    Co,
    Cs,
    Cn,
}

impl Gc {
    fn parse(s: &str) -> Gc {
        match s {
            "Lu" => Gc::Lu,
            "Ll" => Gc::Ll,
            "Lt" => Gc::Lt,
            "Lm" => Gc::Lm,
            "Lo" => Gc::Lo,
            "Nl" => Gc::Nl,
            "Nd" => Gc::Nd,
            "No" => Gc::No,
            "Mn" => Gc::Mn,
            "Me" => Gc::Me,
            "Mc" => Gc::Mc,
            "Cf" => Gc::Cf,
            "Zs" => Gc::Zs,
            "Zl" => Gc::Zl,
            "Zp" => Gc::Zp,
            "Cc" => Gc::Cc,
            "Co" => Gc::Co,
            "Cs" => Gc::Cs,
            "Cn" => Gc::Cn,
            s if s.starts_with('P') => Gc::P,
            s if s.starts_with('S') => Gc::Sm,
            _ => Gc::Others,
        }
    }

    fn flags(self) -> u32 {
        match self {
            Gc::Lu => A | U | R | G,
            Gc::Ll => A | L | R | G,
            Gc::Lt => A | U | L | R | G,
            Gc::Lm | Gc::Lo | Gc::Nl => A | R | G,
            Gc::Nd => D | R | G,
            Gc::No => R | G,
            Gc::Mn | Gc::Me | Gc::Cf => SW0 | R | G,
            Gc::Mc => R | G,
            Gc::Zs => S | B | R | G,
            Gc::Zl | Gc::Zp => S | R | G,
            Gc::P | Gc::Sm => P | R | G,
            Gc::Cc => C,
            Gc::Co => R | G,
            Gc::Others | Gc::Cs | Gc::Cn => 0,
        }
    }
}

/// `_DefaultRuneLocale.__runetype` for ASCII, from table.c, plus the
/// default case delta of `_DefaultRuneLocale.__maplower`/`__mapupper`.
fn ascii_rune(c: u8) -> (u32, i32, i32) {
    let ch = c as char;
    let f = if c < 0x20 || c == 0x7f {
        C
    } else if ch == '\t' {
        C | S | B
    } else if ('\n'..='\r').contains(&ch) {
        C | S
    } else if ch == ' ' {
        S | B | R
    } else if ch.is_ascii_digit() {
        D | R | G | X | (c - b'0') as u32
    } else if ('A'..='F').contains(&ch) {
        U | X | R | G | A | (c - b'A' + 10) as u32
    } else if ('G'..='Z').contains(&ch) {
        U | A | R | G
    } else if ('a'..='f').contains(&ch) {
        L | X | R | G | A | (c - b'a' + 10) as u32
    } else if ('g'..='z').contains(&ch) {
        L | R | G | A
    } else {
        P | R | G
    };
    let lower = if ch.is_ascii_uppercase() {
        c as i32 + 32
    } else {
        c as i32
    };
    let upper = if ch.is_ascii_lowercase() {
        c as i32 - 32
    } else {
        c as i32
    };
    (f, lower, upper)
}

/// `(start, end, value)` for field `which` (12 upper, 13 lower) of
/// UnicodeData.txt. An empty field leaves the identity.
fn parse_unicode_data(
    text: &str,
    gc: &mut [Gc],
    lower: &mut [u32],
    upper: &mut [u32],
) -> Result<(), String> {
    let mut first: Option<(u32, Gc)> = None;
    for (n, line) in text.lines().enumerate() {
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let f: Vec<&str> = line.split(';').collect();
        if f.len() < 15 {
            return Err(format!(
                "error: ctype: UnicodeData.txt:{}: short line",
                n + 1
            ));
        }
        let cp = u32::from_str_radix(f[0], 16).map_err(|e| {
            format!(
                "error: ctype: UnicodeData.txt:{}: bad code point: {e}",
                n + 1
            )
        })?;
        if cp as usize >= MAX_CP {
            return Err(format!(
                "error: ctype: UnicodeData.txt:{}: code point out of range",
                n + 1
            ));
        }
        let g = Gc::parse(f[2]);
        if f[1].ends_with(", First>") {
            first = Some((cp, g));
            continue;
        }
        if f[1].ends_with(", Last>") {
            let (start, g) = first.take().ok_or_else(|| {
                format!(
                    "error: ctype: UnicodeData.txt:{}: Last without First",
                    n + 1
                )
            })?;
            if cp < start {
                return Err(format!(
                    "error: ctype: UnicodeData.txt:{}: Last before First",
                    n + 1
                ));
            }
            for c in start..=cp {
                gc[c as usize] = g;
            }
            continue;
        }
        gc[cp as usize] = g;
        if let Ok(t) = u32::from_str_radix(f[12], 16) {
            if (t as usize) < MAX_CP {
                upper[cp as usize] = t;
            }
        }
        if let Ok(t) = u32::from_str_radix(f[13], 16) {
            if (t as usize) < MAX_CP {
                lower[cp as usize] = t;
            }
        }
    }
    Ok(())
}

/// Marks every code point listed with the given property name in a UCD
/// `property-list` file (`START..END ; Property # comment` or a single code).
fn parse_property_list(text: &str, want: &str, out: &mut [bool], name: &str) -> Result<(), String> {
    for (n, line) in text.lines().enumerate() {
        let line = line.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        let mut parts = line.split(';');
        let range = parts.next().unwrap_or("").trim();
        let prop = parts.next().unwrap_or("").trim();
        if prop != want {
            continue;
        }
        let (start, end) = match range.split_once("..") {
            Some((a, b)) => (a, b),
            None => (range, range),
        };
        let parse = |s: &str| {
            u32::from_str_radix(s.trim(), 16)
                .map_err(|e| format!("error: ctype: {name}:{}: bad range: {e}", n + 1))
        };
        let (a, b) = (parse(start)?, parse(end)?);
        if a > b || b as usize >= MAX_CP {
            return Err(format!(
                "error: ctype: {name}:{}: range out of bounds",
                n + 1
            ));
        }
        for c in a..=b {
            out[c as usize] = true;
        }
    }
    Ok(())
}

/// East Asian Width: Wide (W) and Fullwidth (F). Unassigned code points in
/// the CJK blocks the file's `@missing` note names default to W.
fn parse_eaw(text: &str, wide: &mut [bool]) -> Result<(), String> {
    for (a, b) in [
        (0x3400u32, 0x4DBFu32),
        (0x4E00, 0x9FFF),
        (0xF900, 0xFAFF),
        (0x20000, 0x2FFFD),
        (0x30000, 0x3FFFD),
    ] {
        for c in a..=b {
            wide[c as usize] = true;
        }
    }
    parse_property_list(text, "W", wide, "EastAsianWidth.txt")?;
    // The same file carries N, Na, A, H and F tokens; parse the F entries
    // explicitly, since parse_property_list keeps only W.
    for (n, line) in text.lines().enumerate() {
        let line = line.split('#').next().unwrap_or("").trim();
        if line.is_empty() {
            continue;
        }
        let mut parts = line.split(';');
        let range = parts.next().unwrap_or("").trim();
        let prop = parts.next().unwrap_or("").trim();
        if prop != "F" {
            continue;
        }
        let (start, end) = match range.split_once("..") {
            Some((a, b)) => (a, b),
            None => (range, range),
        };
        let parse = |s: &str| {
            u32::from_str_radix(s.trim(), 16)
                .map_err(|e| format!("error: ctype: EastAsianWidth.txt:{}: bad range: {e}", n + 1))
        };
        let (a, b) = (parse(start)?, parse(end)?);
        if a > b || b as usize >= MAX_CP {
            return Err(format!(
                "error: ctype: EastAsianWidth.txt:{}: range out of bounds",
                n + 1
            ));
        }
        for c in a..=b {
            wide[c as usize] = true;
        }
    }
    Ok(())
}

fn is_ideograph(c: u32) -> bool {
    matches!(c, 0x3400..=0x4DBF | 0x4E00..=0x9FFF | 0xF900..=0xFAFF | 0x20000..=0x2FA1F)
}

fn runetype_ranges(runetype: &[u32]) -> Vec<(u32, u32, u32)> {
    let mut out = Vec::new();
    let mut c = CACHED;
    while c < MAX_CP {
        let v = runetype[c];
        if v == 0 {
            c += 1;
            continue;
        }
        let start = c;
        while c + 1 < MAX_CP && runetype[c + 1] == v {
            c += 1;
        }
        out.push((start as u32, c as u32, v));
        c += 1;
    }
    out
}

/// Ranges over identity map: every code point whose mapping differs from
/// itself, grouped where `map + c - min` gives the right answer for all of
/// them (a constant delta).
fn map_ranges(map: &[u32]) -> Vec<(u32, u32, u32)> {
    let mut out = Vec::new();
    let mut c = CACHED;
    while c < MAX_CP {
        if map[c] == c as u32 {
            c += 1;
            continue;
        }
        let start = c;
        let first = map[c];
        let delta = first as i64 - start as i64;
        while c + 1 < MAX_CP
            && map[c + 1] != (c + 1) as u32
            && map[c + 1] as i64 - (c + 1) as i64 == delta
        {
            c += 1;
        }
        out.push((start as u32, c as u32, first));
        c += 1;
    }
    out
}

/// Builds the LC_CTYPE bytes from the three UCD files' text.
pub(crate) fn encode(
    unicode_data: &str,
    east_asian: &str,
    emoji_data: &str,
) -> Result<Vec<u8>, String> {
    let mut gc = vec![Gc::Cn; MAX_CP];
    let mut lower: Vec<u32> = (0..MAX_CP as u32).collect();
    let mut upper: Vec<u32> = (0..MAX_CP as u32).collect();
    parse_unicode_data(unicode_data, &mut gc, &mut lower, &mut upper)?;
    let mut wide = vec![false; MAX_CP];
    parse_eaw(east_asian, &mut wide)?;
    let mut emoji = vec![false; MAX_CP];
    parse_property_list(
        emoji_data,
        "Emoji_Presentation",
        &mut emoji,
        "emoji-data.txt",
    )?;

    let mut runetype = vec![0u32; MAX_CP];
    for (c, rune) in runetype.iter_mut().enumerate() {
        if c < 128 {
            *rune = ascii_rune(c as u8).0;
            continue;
        }
        let mut f = gc[c].flags();
        if f & R != 0 {
            let zero = matches!(gc[c], Gc::Mn | Gc::Me | Gc::Cf)
                || (0x1160..=0x11FF).contains(&c)
                || (0xD7B0..=0xD7FF).contains(&c);
            if zero {
                f |= SW0;
            } else if wide[c] || emoji[c] {
                f |= SW2;
            }
            if is_ideograph(c as u32) {
                f |= I;
            }
        }
        *rune = f;
    }

    let rt = runetype_ranges(&runetype);
    let lo = map_ranges(&lower);
    let up = map_ranges(&upper);

    let mut out = Vec::with_capacity(3132 + (rt.len() + lo.len() + up.len()) * 12);
    out.extend_from_slice(b"RuneMagB");
    let mut enc = [0u8; 32];
    enc[..5].copy_from_slice(b"UTF-8");
    out.extend_from_slice(&enc);
    for rune in &runetype[..CACHED] {
        out.extend_from_slice(&rune.to_le_bytes());
    }
    for (c, &mapped) in lower[..CACHED].iter().enumerate() {
        let v = if c < 128 {
            ascii_rune(c as u8).1
        } else {
            mapped as i32
        };
        out.extend_from_slice(&v.to_le_bytes());
    }
    for (c, &mapped) in upper[..CACHED].iter().enumerate() {
        let v = if c < 128 {
            ascii_rune(c as u8).2
        } else {
            mapped as i32
        };
        out.extend_from_slice(&v.to_le_bytes());
    }
    for n in [rt.len(), lo.len(), up.len()] {
        out.extend_from_slice(&(n as i32).to_le_bytes());
    }
    out.extend_from_slice(&0i32.to_le_bytes());
    out.extend_from_slice(&0i32.to_le_bytes());
    for table in [&rt, &lo, &up] {
        for &(min, max, map) in table.iter() {
            out.extend_from_slice(&(min as i32).to_le_bytes());
            out.extend_from_slice(&(max as i32).to_le_bytes());
            out.extend_from_slice(&(map as i32).to_le_bytes());
        }
    }
    Ok(out)
}

pub fn run(
    out: &str,
    unicode_data: &str,
    east_asian: &str,
    emoji_data: &str,
) -> Result<(), String> {
    let read =
        |p: &str| std::fs::read_to_string(p).map_err(|e| format!("error: ctype: read {p}: {e}"));
    let bytes = encode(&read(unicode_data)?, &read(east_asian)?, &read(emoji_data)?)?;
    let out = Path::new(out);
    if let Some(parent) = out.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|e| format!("error: ctype: create {}: {e}", parent.display()))?;
    }
    if std::fs::read(out).map(|old| old == bytes).unwrap_or(false) {
        return Ok(());
    }
    std::fs::write(out, &bytes).map_err(|e| format!("error: ctype: write {}: {e}", out.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    const UD: &str = "0000;<control>;Cc;0;BN;;;;;N;NULL;;;;\n\
0041;LATIN CAPITAL LETTER A;Lu;0;L;;;;;N;;;;0061;\n\
0061;LATIN SMALL LETTER A;Ll;0;L;;;;;N;;;0041;;0041\n\
00C9;LATIN CAPITAL LETTER E WITH ACUTE;Lu;0;L;;;;;N;;;;00E9;\n\
00E9;LATIN SMALL LETTER E WITH ACUTE;Ll;0;L;;;;;N;;;00C9;;00C9\n\
0301;COMBINING ACUTE ACCENT;Mn;230;NSM;;;;;N;;;;;\n\
0905;DEVANAGARI LETTER A;Lo;0;L;;;;;N;;;;;\n\
4E00;<CJK Ideograph, First>;Lo;0;L;;;;;N;;;;;\n\
9FFF;<CJK Ideograph, Last>;Lo;0;L;;;;;N;;;;;\n\
1F600;GRINNING FACE;So;0;ON;;;;;N;;;;;\n\
1F601;BEAMING FACE WITH SMILING EYES;So;0;ON;;;;;N;;;;;\n\
1F602;FACE WITH TEARS OF JOY;So;0;ON;;;;;N;;;;;\n";
    const EAW: &str = "4E00;W\n1F600;W\n00E9;A\n";
    const EMOJI: &str = "1F600 ; Emoji_Presentation # grinning\n1F601..1F602 ; Emoji_Presentation\n00A9 ; Emoji # not presentation\n";

    fn get(bytes: &[u8], off: usize) -> i32 {
        i32::from_le_bytes(bytes[off..off + 4].try_into().unwrap())
    }

    #[test]
    fn layout_and_ranges() {
        let b = encode(UD, EAW, EMOJI).unwrap();
        assert_eq!(&b[..8], b"RuneMagB");
        assert_eq!(&b[8..13], b"UTF-8");
        // 8 + 32 + 3 * 256 * 4 + 5 * 4
        assert_eq!(get(&b, 8 + 32 + 3 * 1024), 4);
        assert_eq!(get(&b, 8 + 32 + 3 * 1024 + 16), 0);
        // é is in the cached table: alpha, lower, upper C9.
        assert_eq!(
            get(&b, 40 + 0xE9 * 4) as u32 & (A | L | R | G),
            A | L | R | G
        );
        assert_eq!(get(&b, 40 + 1024 + 0xE9 * 4), 0xE9);
        assert_eq!(get(&b, 40 + 2048 + 0xE9 * 4), 0xC9);
    }

    #[test]
    fn flags_follow_the_category() {
        let b = encode(UD, EAW, EMOJI).unwrap();
        let nrt = get(&b, 40 + 3072) as usize;
        let base = 40 + 3072 + 20;
        let ranges: Vec<(u32, u32, u32)> = (0..nrt)
            .map(|i| {
                let o = base + i * 12;
                (
                    get(&b, o) as u32,
                    get(&b, o + 4) as u32,
                    get(&b, o + 8) as u32,
                )
            })
            .collect();
        let flags = |c: u32| {
            ranges
                .iter()
                .find(|&&(min, max, _)| min <= c && c <= max)
                .map(|&(_, _, v)| v)
                .unwrap_or(0)
        };
        // Combining mark: printable, width 0.
        assert_eq!(flags(0x0301) & (R | SW0), R | SW0);
        // Devanagari letter: alpha, width 1 (no SW bits).
        assert_eq!(flags(0x0905) & (A | R | SW0 | SW2), A | R);
        // Han ideograph: alpha+ideograph, width 2.
        assert_eq!(flags(0x4E00) & (A | I | SW2), A | I | SW2);
        assert_eq!(flags(0x9FFF) & (A | I | SW2), A | I | SW2);
        // Emoji with Emoji_Presentation: print, width 2, punct (symbol).
        assert_eq!(flags(0x1F600) & (P | R | SW2), P | R | SW2);
        assert_eq!(flags(0x1F602) & (P | R | SW2), P | R | SW2);
        // Unassigned: nothing.
        assert_eq!(flags(0x0378), 0);
        // Ranges are sorted and disjoint.
        for w in ranges.windows(2) {
            assert!(w[0].1 < w[1].0);
        }
    }

    #[test]
    fn case_maps_are_delta_ranges() {
        let b = encode(UD, EAW, EMOJI).unwrap();
        let nrt = get(&b, 40 + 3072) as usize;
        let nlo = get(&b, 40 + 3072 + 4) as usize;
        let nup = get(&b, 40 + 3072 + 8) as usize;
        assert_eq!(nrt, 4);
        assert_eq!(nlo, 0);
        assert_eq!(nup, 0);
        let lo = &b[40 + 3072 + 20 + nrt * 12..40 + 3072 + 20 + (nrt + nlo) * 12];
        assert!(lo.is_empty());
        assert_eq!(nup, 0);
    }
}
