// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//! Chained fixups of a kernel collection (Docs/design/BOOT-TRUST.md section 10).
//!
//! A place that holds an address of the collection holds, in the file, the
//! address as an offset from the collection's base and the distance to the
//! next such place on its page. xnu walks these chains at boot and writes the
//! addresses for the slide it runs at (`osfmk/mach/dyld_kernel_fixups.h`,
//! `EXTERNAL_HEADERS/mach-o/fixup-chains.h`). This module writes the chains
//! and reads them back the way xnu does.

use crate::util::{put_u32, put_u64, rd32, rd64};

/// `DYLD_CHAINED_PTR_64_KERNEL_CACHE`: the next place is a multiple of 4 bytes on.
pub const PTR_64_KERNEL_CACHE: u16 = 8;
/// `DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE`: the next place is any number of bytes on.
pub const PTR_X86_64_KERNEL_CACHE: u16 = 11;
/// `DYLD_CHAINED_PTR_START_NONE`: the page has no place.
const START_NONE: u16 = 0xffff;
/// `DYLD_CHAINED_IMPORT`; the collection has no imports.
const IMPORT_FORMAT: u32 = 1;

const HEADER_SIZE: usize = 28;
const STARTS_AT: usize = 32;
const SEGMENT_FIXED: usize = 22;
const TARGET_BITS: u32 = 30;
const NEXT_BITS: u32 = 12;
const NEXT_SHIFT: u32 = 51;

fn fail(what: &str) -> String {
    format!("error: E-KERNELCACHE: chained fixups: {what}")
}

fn put_u16(data: &mut [u8], at: usize, value: u16) {
    data[at..at + 2].copy_from_slice(&value.to_le_bytes());
}

fn rd16(data: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([data[at], data[at + 1]])
}

fn round8(value: usize) -> usize {
    (value + 7) & !7
}

/// One segment whose pages hold chains.
#[derive(Clone, Copy, Debug)]
pub struct Region {
    /// The segment's place among the collection's top-level segments.
    pub index: usize,
    pub vmaddr: u64,
    pub vmsize: u64,
}

/// What the chains of one collection are measured against.
#[derive(Clone, Copy, Debug)]
pub struct Frame {
    /// Address of the collection's header: page offsets count from it.
    pub header_va: u64,
    /// Address that file offset 0 holds.
    pub file_va: u64,
    /// Address the 30-bit offsets count from.
    pub target_base: u64,
    /// First address past the collection.
    pub end_va: u64,
    pub page_size: u64,
    pub format: u16,
    /// How many top-level segments the collection has.
    pub segment_count: usize,
}

fn stride(format: u16) -> u64 {
    if format == PTR_64_KERNEL_CACHE {
        4
    } else {
        1
    }
}

fn pages(region: &Region, page_size: u64) -> u64 {
    region.vmsize.div_ceil(page_size)
}

/// The size of the chain data for these regions: it does not depend on where
/// the places are, so the layout can be made before any kext is relocated.
pub fn blob_size(frame: &Frame, regions: &[Region]) -> Result<usize, String> {
    let mut size = round8(STARTS_AT + 4 + 4 * frame.segment_count);
    for region in regions {
        let count = pages(region, frame.page_size);
        if count > u64::from(u16::MAX) {
            return Err(fail(&format!(
                "a segment of 0x{:x} bytes has more pages than a chain start table holds",
                region.vmsize
            )));
        }
        size += round8(SEGMENT_FIXED + 2 * count as usize);
    }
    Ok(size)
}

/// Turns the final address at each place into its chained form in `file` and
/// returns the chain data for the collection's link-edit segment.
pub fn write(
    file: &mut [u8],
    frame: &Frame,
    regions: &[Region],
    sites: &[u64],
) -> Result<Vec<u8>, String> {
    let mut sorted = sites.to_vec();
    sorted.sort_unstable();
    for pair in sorted.windows(2) {
        if pair[1] - pair[0] < 8 {
            return Err(fail(&format!(
                "places 0x{:x} and 0x{:x} overlap",
                pair[0], pair[1]
            )));
        }
    }
    let mut blob = vec![0u8; blob_size(frame, regions)?];
    put_u32(&mut blob, 0, 0);
    put_u32(&mut blob, 4, STARTS_AT as u32);
    let end = blob.len() as u32;
    put_u32(&mut blob, 8, end);
    put_u32(&mut blob, 12, end);
    put_u32(&mut blob, 16, 0);
    put_u32(&mut blob, 20, IMPORT_FORMAT);
    put_u32(&mut blob, 24, 0);
    const { assert!(HEADER_SIZE <= STARTS_AT) };
    put_u32(&mut blob, STARTS_AT, frame.segment_count as u32);
    let mut at = round8(STARTS_AT + 4 + 4 * frame.segment_count);
    let step = stride(frame.format);
    let mut placed = 0usize;
    for region in regions {
        if region.index >= frame.segment_count {
            return Err(fail("a segment index is past the segment count"));
        }
        let count = pages(region, frame.page_size) as usize;
        put_u32(
            &mut blob,
            STARTS_AT + 4 + 4 * region.index,
            (at - STARTS_AT) as u32,
        );
        put_u32(&mut blob, at, (SEGMENT_FIXED + 2 * count) as u32);
        put_u16(&mut blob, at + 4, frame.page_size as u16);
        put_u16(&mut blob, at + 6, frame.format);
        put_u64(&mut blob, at + 8, region.vmaddr - frame.header_va);
        put_u32(&mut blob, at + 16, 0);
        put_u16(&mut blob, at + 20, count as u16);
        for page in 0..count {
            put_u16(&mut blob, at + SEGMENT_FIXED + 2 * page, START_NONE);
        }
        let region_end = region.vmaddr + region.vmsize;
        let first = sorted.partition_point(|site| *site < region.vmaddr);
        let last = sorted.partition_point(|site| *site < region_end);
        for (offset, site) in sorted[first..last].iter().enumerate() {
            let index = first + offset;
            if *site + 8 > region_end {
                return Err(fail(&format!("place 0x{site:x} runs past its segment")));
            }
            let page = ((*site - region.vmaddr) / frame.page_size) as usize;
            let starts_page = index == first
                || (sorted[index - 1] - region.vmaddr) / frame.page_size != page as u64;
            if starts_page {
                put_u16(
                    &mut blob,
                    at + SEGMENT_FIXED + 2 * page,
                    ((*site - region.vmaddr) % frame.page_size) as u16,
                );
            }
            let next = match sorted.get(index + 1) {
                Some(following)
                    if index + 1 < last
                        && (*following - region.vmaddr) / frame.page_size == page as u64 =>
                {
                    let distance = *following - *site;
                    if distance % step != 0 {
                        return Err(fail(&format!(
                            "places 0x{site:x} and 0x{following:x} are not {step} bytes apart"
                        )));
                    }
                    distance / step
                }
                _ => 0,
            };
            if next >= 1 << NEXT_BITS {
                return Err(fail(&format!(
                    "the place after 0x{site:x} is too far for one chain"
                )));
            }
            let file_at = usize::try_from(*site - frame.file_va)
                .ok()
                .filter(|file_at| file_at + 8 <= file.len())
                .ok_or_else(|| fail(&format!("place 0x{site:x} is outside the file")))?;
            let value = rd64(file, file_at);
            if value >= frame.file_va && value < frame.target_base {
                return Err(fail(&format!(
                    "place 0x{site:x} holds 0x{value:x}, below 0x{:x}, the lowest segment the collection lists and the address xnu counts from",
                    frame.target_base
                )));
            }
            if value < frame.target_base || value >= frame.end_va {
                return Err(fail(&format!(
                    "place 0x{site:x} holds 0x{value:x}, which is no address of the collection"
                )));
            }
            let target = value - frame.target_base;
            if target >= 1 << TARGET_BITS {
                return Err(fail(&format!(
                    "place 0x{site:x} holds 0x{value:x}, too far above the base for a chain"
                )));
            }
            put_u64(file, file_at, target | (next << NEXT_SHIFT));
            placed += 1;
        }
        at += round8(SEGMENT_FIXED + 2 * count);
    }
    if placed != sorted.len() {
        return Err(fail(&format!(
            "{} places lie outside the segments that hold chains",
            sorted.len() - placed
        )));
    }
    Ok(blob)
}

/// Walks the chains as xnu does for slide 0: every place gets its address
/// back. Returns the places, in the order they were visited.
pub fn resolve(file: &mut [u8], frame: &Frame, blob: &[u8]) -> Result<Vec<u64>, String> {
    if blob.len() < STARTS_AT + 4 {
        return Err(fail("the data is shorter than its header"));
    }
    if rd32(blob, 0) != 0 || rd32(blob, 4) as usize != STARTS_AT {
        return Err(fail("the header has another version or layout"));
    }
    if rd32(blob, 16) != 0 {
        return Err(fail("the collection has imports"));
    }
    let count = rd32(blob, STARTS_AT) as usize;
    if count != frame.segment_count {
        return Err(fail(&format!(
            "{count} segments, but the collection has {}",
            frame.segment_count
        )));
    }
    if blob.len() < STARTS_AT + 4 + 4 * count {
        return Err(fail("the segment table runs past the data"));
    }
    let step = stride(frame.format);
    let mut sites = Vec::new();
    for index in 0..count {
        let offset = rd32(blob, STARTS_AT + 4 + 4 * index) as usize;
        if offset == 0 {
            continue;
        }
        let at = STARTS_AT + offset;
        if at + SEGMENT_FIXED > blob.len() {
            return Err(fail("a segment's start table runs past the data"));
        }
        let page_size = u64::from(rd16(blob, at + 4));
        let format = rd16(blob, at + 6);
        let segment_offset = rd64(blob, at + 8);
        let page_count = rd16(blob, at + 20) as usize;
        if page_size != frame.page_size || format != frame.format {
            return Err(fail(&format!(
                "segment {index} has page size 0x{page_size:x} and pointer format {format}"
            )));
        }
        if rd32(blob, at) as usize != SEGMENT_FIXED + 2 * page_count
            || at + SEGMENT_FIXED + 2 * page_count > blob.len()
        {
            return Err(fail(
                "a segment's start table has another size than it says",
            ));
        }
        for page in 0..page_count {
            let start = rd16(blob, at + SEGMENT_FIXED + 2 * page);
            if start == START_NONE {
                continue;
            }
            if u64::from(start) >= page_size {
                // xnu does not walk a page with more than one start.
                return Err(fail(&format!(
                    "segment {index} page {page} has a start xnu does not walk"
                )));
            }
            let page_va = frame.header_va + segment_offset + page as u64 * page_size;
            let mut site = page_va + u64::from(start);
            loop {
                let file_at = site
                    .checked_sub(frame.file_va)
                    .and_then(|file_at| usize::try_from(file_at).ok())
                    .filter(|file_at| file_at + 8 <= file.len())
                    .ok_or_else(|| fail(&format!("place 0x{site:x} is outside the file")))?;
                let raw = rd64(file, file_at);
                let target = raw & ((1 << TARGET_BITS) - 1);
                let next = (raw >> NEXT_SHIFT) & ((1 << NEXT_BITS) - 1);
                if raw >> 63 != 0
                    || (raw >> TARGET_BITS) & ((1 << (NEXT_SHIFT - TARGET_BITS)) - 1) != 0
                {
                    return Err(fail(&format!(
                        "place 0x{site:x} holds 0x{raw:x}, which is no plain chained address"
                    )));
                }
                let value = frame.target_base + target;
                if value >= frame.end_va {
                    return Err(fail(&format!(
                        "place 0x{site:x} names 0x{value:x}, past the collection"
                    )));
                }
                put_u64(file, file_at, value);
                sites.push(site);
                if next == 0 {
                    break;
                }
                let following = site + next * step;
                if following - site < 8 || (following - page_va) / page_size != 0 {
                    return Err(fail(&format!(
                        "the chain at 0x{site:x} leaves its page or overlaps"
                    )));
                }
                site = following;
            }
        }
    }
    Ok(sites)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn frame(format: u16) -> Frame {
        Frame {
            header_va: 0x10_3000,
            file_va: 0x10_0000,
            target_base: 0x10_0000,
            end_va: 0x10_9000,
            page_size: 0x1000,
            format,
            segment_count: 3,
        }
    }

    fn image() -> Vec<u8> {
        vec![0u8; 0x9000]
    }

    fn region() -> Region {
        Region {
            index: 2,
            vmaddr: 0x10_5000,
            vmsize: 0x3000,
        }
    }

    fn put(file: &mut [u8], frame: &Frame, site: u64, value: u64) {
        put_u64(file, (site - frame.file_va) as usize, value);
    }

    #[test]
    fn places_come_back_as_they_were() {
        for format in [PTR_X86_64_KERNEL_CACHE, PTR_64_KERNEL_CACHE] {
            let frame = frame(format);
            let mut file = image();
            // Two on one page, one that crosses into the next page, one alone.
            let sites = [0x10_5008u64, 0x10_5ff8, 0x10_6ffc, 0x10_7800];
            let values = [0x10_0000u64, 0x10_8ff8, 0x10_5008, 0x10_3000];
            for (site, value) in sites.iter().zip(values) {
                put(&mut file, &frame, *site, value);
            }
            let plain = file.clone();
            let blob = write(&mut file, &frame, &[region()], &sites).unwrap();
            assert_eq!(blob.len(), blob_size(&frame, &[region()]).unwrap());
            assert_ne!(file, plain);
            let mut seen = resolve(&mut file, &frame, &blob).unwrap();
            seen.sort_unstable();
            assert_eq!(seen, sites);
            assert_eq!(file, plain);
        }
    }

    #[test]
    fn a_place_that_holds_no_address_of_the_collection_is_refused() {
        let frame = frame(PTR_X86_64_KERNEL_CACHE);
        for value in [0u64, 0x0f_ffff, 0x10_9000, u64::MAX] {
            let mut file = image();
            put(&mut file, &frame, 0x10_5008, value);
            let err = write(&mut file, &frame, &[region()], &[0x10_5008]).unwrap_err();
            assert!(err.contains("no address of the collection"), "{err}");
        }
    }

    #[test]
    fn places_that_overlap_or_lie_outside_are_refused() {
        let frame = frame(PTR_X86_64_KERNEL_CACHE);
        let mut file = image();
        put(&mut file, &frame, 0x10_5008, 0x10_0000);
        put(&mut file, &frame, 0x10_500c, 0x10_0000);
        let err = write(&mut file, &frame, &[region()], &[0x10_5008, 0x10_500c]).unwrap_err();
        assert!(err.contains("overlap"), "{err}");
        let mut file = image();
        put(&mut file, &frame, 0x10_4000, 0x10_0000);
        let err = write(&mut file, &frame, &[region()], &[0x10_4000]).unwrap_err();
        assert!(err.contains("outside the segments"), "{err}");
        let mut file = image();
        let err = write(&mut file, &frame, &[region()], &[0x10_7ffc]).unwrap_err();
        assert!(err.contains("runs past its segment"), "{err}");
    }

    #[test]
    fn places_of_the_arm64_form_are_four_bytes_apart() {
        let frame = frame(PTR_64_KERNEL_CACHE);
        let mut file = image();
        put(&mut file, &frame, 0x10_5008, 0x10_0000);
        put(&mut file, &frame, 0x10_5012, 0x10_0000);
        let err = write(&mut file, &frame, &[region()], &[0x10_5008, 0x10_5012]).unwrap_err();
        assert!(err.contains("not 4 bytes apart"), "{err}");
    }

    #[test]
    fn a_changed_chain_is_refused() {
        let frame = frame(PTR_X86_64_KERNEL_CACHE);
        let mut file = image();
        put(&mut file, &frame, 0x10_5008, 0x10_0000);
        put(&mut file, &frame, 0x10_5010, 0x10_0000);
        let blob = write(&mut file, &frame, &[region()], &[0x10_5008, 0x10_5010]).unwrap();
        // A next that overlaps the place itself.
        let mut bad = file.clone();
        put(&mut bad, &frame, 0x10_5008, 4 << NEXT_SHIFT);
        assert!(resolve(&mut bad, &frame, &blob).is_err());
        // A bit that is no part of a plain chained address.
        let mut bad = file.clone();
        put(&mut bad, &frame, 0x10_5010, 1 << 40);
        assert!(resolve(&mut bad, &frame, &blob).is_err());
        // A start table that is cut short.
        assert!(resolve(&mut file.clone(), &frame, &blob[..blob.len() - 8]).is_err());
        // Another segment count.
        let mut other = frame;
        other.segment_count = 4;
        assert!(resolve(&mut file, &other, &blob).is_err());
    }
}
