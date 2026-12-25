// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `LC_SEGMENT_SPLIT_INFO` version 2 (design-kernel-collection.md 6, arm64
//! additions; ADR-172): the list of references between sections that ld64
//! `-add_split_seg_info` (kernel) and `-kext` (arm64 kexts) record, so that a
//! segment can move by a different amount than the segments it refers to.
//!
//! The encoding, written from Apple's published format description in
//! dyld's `mach_o/SplitSeg.cpp` (APSL-2.0, read as reference):
//!
//! ```text
//! Whole         := 0x7f <count> FromToSection*
//! FromToSection := <from-sect> <to-sect> <count> ToOffset*
//! ToOffset      := <to-offset-delta> <count> FromOffset*
//! FromOffset    := <kind> <count> <from-offset-delta>*
//! ```
//!
//! Every number is a ULEB128. Section index 0 is the mach header; index n >= 1
//! is the n-th section in load-command order. Offsets are relative to the
//! section's address.

pub const SPLIT_V2_FORMAT: u8 = 0x7f;

pub const KIND_POINTER_64: u8 = 2;
pub const KIND_DELTA_32: u8 = 3;
pub const KIND_DELTA_64: u8 = 4;
pub const KIND_ARM64_ADRP: u8 = 5;
pub const KIND_ARM64_OFF12: u8 = 6;
pub const KIND_ARM64_BR26: u8 = 7;
pub const KIND_IMAGE_OFF_32: u8 = 12;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SplitRef {
    pub kind: u8,
    pub from_sect: u32,
    pub to_sect: u32,
    pub from_off: u64,
    pub to_off: u64,
}

fn uleb(data: &[u8], at: &mut usize) -> Result<u64, String> {
    let mut value = 0u64;
    let mut shift = 0u32;
    loop {
        let byte = *data
            .get(*at)
            .ok_or_else(|| String::from("split info: ULEB128 runs past the end"))?;
        *at += 1;
        if shift >= 64 || (shift == 63 && byte & 0x7e != 0) {
            return Err(String::from("split info: ULEB128 overflows 64 bits"));
        }
        value |= u64::from(byte & 0x7f) << shift;
        if byte & 0x80 == 0 {
            return Ok(value);
        }
        shift += 7;
    }
}

/// Parses version 2 split-segment info. An empty blob carries no references.
/// Version 1 (no 0x7f marker) is refused: it cannot say which section a
/// reference targets.
pub fn parse_v2(data: &[u8]) -> Result<Vec<SplitRef>, String> {
    if data.is_empty() {
        return Ok(Vec::new());
    }
    if data[0] != SPLIT_V2_FORMAT {
        return Err(String::from(
            "split info: not version 2 (no 0x7f marker); only v2 says which section a reference targets",
        ));
    }
    let mut at = 1usize;
    let mut out = Vec::new();
    let sections = uleb(data, &mut at)?;
    for _ in 0..sections {
        let from_sect = uleb(data, &mut at)?;
        let to_sect = uleb(data, &mut at)?;
        if from_sect > u64::from(u32::MAX) || to_sect > u64::from(u32::MAX) {
            return Err(String::from("split info: section index out of range"));
        }
        let to_count = uleb(data, &mut at)?;
        let mut to_off = 0u64;
        for _ in 0..to_count {
            to_off = to_off
                .checked_add(uleb(data, &mut at)?)
                .ok_or_else(|| String::from("split info: target offset overflows"))?;
            let from_count = uleb(data, &mut at)?;
            for _ in 0..from_count {
                let kind = uleb(data, &mut at)?;
                if kind == 0 || kind > 13 {
                    return Err(format!("split info: bad kind {kind}"));
                }
                let deltas = uleb(data, &mut at)?;
                let mut from_off = 0u64;
                for _ in 0..deltas {
                    from_off = from_off
                        .checked_add(uleb(data, &mut at)?)
                        .ok_or_else(|| String::from("split info: source offset overflows"))?;
                    out.push(SplitRef {
                        kind: kind as u8,
                        from_sect: from_sect as u32,
                        to_sect: to_sect as u32,
                        from_off,
                        to_off,
                    });
                }
            }
        }
    }
    // ld64 pads the blob to pointer size with zeros.
    if data[at..].iter().any(|byte| *byte != 0) {
        return Err(String::from(
            "split info: trailing bytes after the last entry",
        ));
    }
    Ok(out)
}

/// Whether `insn` is an ADRP. ld64 may have relaxed a split info ADRP site to
/// an ADR or a NOP after it wrote the split info; such a site holds no page
/// number to rewrite, so the caller refuses it when the move changes the
/// distance it spans.
pub fn is_adrp(insn: u32) -> bool {
    insn & 0x9f00_0000 == 0x9000_0000
}

/// Rewrites the ADRP instruction at `insn` (at `from` after the move) so that
/// it names the page of `to`. A relaxed site (not an ADRP) is returned as it
/// is; see `is_adrp`.
pub fn adrp(insn: u32, from: u64, to: u64) -> Result<u32, String> {
    if !is_adrp(insn) {
        return Ok(insn);
    }
    let pages = ((to & !0xfff) as i64).wrapping_sub((from & !0xfff) as i64) >> 12;
    if !(-(1i64 << 20)..(1i64 << 20)).contains(&pages) {
        return Err(format!(
            "ADRP at 0x{from:x} cannot reach 0x{to:x} (more than 4 GiB away)"
        ));
    }
    let imm = pages as u64 as u32;
    Ok((insn & 0x9f00_001f) | ((imm & 0x3) << 29) | (((imm >> 2) & 0x7ffff) << 5))
}

/// Rewrites the B/BL instruction at `from` so that it branches to `to`.
pub fn br26(insn: u32, from: u64, to: u64) -> Result<u32, String> {
    let distance = (to as i64).wrapping_sub(from as i64);
    if distance & 3 != 0 || !(-(1i64 << 27)..(1i64 << 27)).contains(&distance) {
        return Err(format!(
            "branch at 0x{from:x} cannot reach 0x{to:x} (more than 128 MiB away)"
        ));
    }
    Ok((insn & 0xfc00_0000) | (((distance >> 2) as u32) & 0x03ff_ffff))
}

#[cfg(test)]
fn push_uleb(out: &mut Vec<u8>, mut value: u64) {
    loop {
        let byte = (value & 0x7f) as u8;
        value >>= 7;
        if value == 0 {
            out.push(byte);
            return;
        }
        out.push(byte | 0x80);
    }
}

#[cfg(test)]
pub fn encode(refs: &[SplitRef]) -> Vec<u8> {
    let mut out = vec![SPLIT_V2_FORMAT];
    push_uleb(&mut out, refs.len() as u64);
    for entry in refs {
        push_uleb(&mut out, u64::from(entry.from_sect));
        push_uleb(&mut out, u64::from(entry.to_sect));
        push_uleb(&mut out, 1);
        push_uleb(&mut out, entry.to_off);
        push_uleb(&mut out, 1);
        push_uleb(&mut out, u64::from(entry.kind));
        push_uleb(&mut out, 1);
        push_uleb(&mut out, entry.from_off);
    }
    while out.len() % 8 != 0 {
        out.push(0);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_nested_groups_and_accumulates_offsets() {
        // one section pair, two targets; the second target has two kinds.
        let mut blob = vec![SPLIT_V2_FORMAT];
        for value in [1u64, 3, 5, 2, 0x10, 1, KIND_ARM64_ADRP as u64, 2, 4, 8] {
            push_uleb(&mut blob, value);
        }
        for value in [
            0x20u64,
            2,
            KIND_ARM64_OFF12 as u64,
            1,
            12,
            KIND_POINTER_64 as u64,
            1,
            300,
        ] {
            push_uleb(&mut blob, value);
        }
        let refs = parse_v2(&blob).unwrap();
        assert_eq!(refs.len(), 4);
        assert_eq!((refs[0].from_off, refs[0].to_off), (4, 0x10));
        assert_eq!((refs[1].from_off, refs[1].to_off), (12, 0x10));
        assert_eq!(refs[2].kind, KIND_ARM64_OFF12);
        assert_eq!((refs[2].from_off, refs[2].to_off), (12, 0x30));
        assert_eq!((refs[3].from_off, refs[3].to_off), (300, 0x30));
        assert!(refs.iter().all(|r| r.from_sect == 3 && r.to_sect == 5));
    }

    #[test]
    fn round_trips_the_test_encoder() {
        let refs = vec![
            SplitRef {
                kind: KIND_ARM64_BR26,
                from_sect: 2,
                to_sect: 7,
                from_off: 0x44,
                to_off: 0x1000,
            },
            SplitRef {
                kind: KIND_DELTA_32,
                from_sect: 0,
                to_sect: 1,
                from_off: 0,
                to_off: 9,
            },
        ];
        assert_eq!(parse_v2(&encode(&refs)).unwrap(), refs);
    }

    #[test]
    fn refuses_v1_bad_kinds_and_truncation() {
        assert!(parse_v2(&[0x01, 0x02]).unwrap_err().contains("version 2"));
        let mut bad = vec![SPLIT_V2_FORMAT];
        for value in [1u64, 1, 1, 1, 0, 1, 14, 1, 0] {
            push_uleb(&mut bad, value);
        }
        assert!(parse_v2(&bad).unwrap_err().contains("bad kind"));
        assert!(parse_v2(&[SPLIT_V2_FORMAT, 0x81]).is_err());
        assert!(parse_v2(&[SPLIT_V2_FORMAT, 0, 5])
            .unwrap_err()
            .contains("trailing"));
        assert!(parse_v2(&[]).unwrap().is_empty());
    }

    #[test]
    fn adrp_and_br26_encode_the_moved_distance() {
        // adrp x0, #0 at 0x1000 retargeted to 0x5123 is +4 pages.
        let insn = adrp(0x9000_0000, 0x1000, 0x5123).unwrap();
        assert_eq!(insn, 0x9000_0000 | (1 << 5));
        let back = adrp(0x9000_0000, 0x5000, 0x1000).unwrap();
        // -4 pages: immlo = 0, immhi = 0x7ffff
        assert_eq!(back, 0x9000_0000 | (0x7ffff << 5));
        // a relaxed ADR is left alone
        assert_eq!(adrp(0x1000_0000, 0, 0x10_0000).unwrap(), 0x1000_0000);
        assert!(is_adrp(0x9000_0000) && is_adrp(0xf000_0010));
        assert!(!is_adrp(0x1000_0000) && !is_adrp(0xd503_201f));
        assert!(adrp(0x9000_0000, 0, 1u64 << 33).is_err());
        // bl +0x10
        assert_eq!(br26(0x9400_0000, 0x100, 0x110).unwrap(), 0x9400_0004);
        assert_eq!(br26(0x1400_0000, 0x110, 0x100).unwrap(), 0x17ff_fffc);
        assert!(br26(0x9400_0000, 0, 1 << 28).is_err());
    }
}
