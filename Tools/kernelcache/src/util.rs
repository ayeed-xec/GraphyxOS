// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#![allow(dead_code)]

pub const MH_MAGIC_64: u32 = 0xfeed_facf;
pub const MH_EXECUTE: u32 = 2;
pub const MH_DYLIB: u32 = 6;
pub const MH_BUNDLE: u32 = 8;
pub const MH_KEXT_BUNDLE: u32 = 0xb;
pub const MH_FILESET: u32 = 0xc;

pub const MH_DYLIB_IN_CACHE: u32 = 0x8000_0000;

pub const CPU_TYPE_X86_64: u32 = 0x0100_0007;
pub const CPU_TYPE_ARM64: u32 = 0x0100_000c;

pub const VM_PROT_READ: u32 = 1;
pub const VM_PROT_WRITE: u32 = 2;
pub const VM_PROT_EXECUTE: u32 = 4;

/// x86_64 physical-address base: PA = VA - X86_KERNEL_BASE.
pub const X86_KERNEL_BASE: u64 = 0xffff_ff80_0000_0000;
pub const PAGE_SIZE: usize = 0x1000;
pub const ARM64_PAGE_SIZE: usize = 0x4000;

pub fn round_up(value: usize, unit: usize) -> usize {
    debug_assert!(unit.is_power_of_two());
    (value + unit - 1) & !(unit - 1)
}

pub fn round_down(value: u64, unit: u64) -> u64 {
    value & !(unit - 1)
}

pub fn align_up_u64(value: u64, unit: u64) -> u64 {
    (value + unit - 1) & !(unit - 1)
}

pub fn align_down_usize(value: usize, unit: usize) -> usize {
    value & !(unit - 1)
}

pub fn rd32(data: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

pub fn rd64(data: &[u8], at: usize) -> u64 {
    let mut bytes = [0u8; 8];
    bytes.copy_from_slice(&data[at..at + 8]);
    u64::from_le_bytes(bytes)
}

pub fn put_u32(data: &mut [u8], at: usize, value: u32) {
    data[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

pub fn put_u64(data: &mut [u8], at: usize, value: u64) {
    data[at..at + 8].copy_from_slice(&value.to_le_bytes());
}

pub fn put_i32(data: &mut [u8], at: usize, value: i32) {
    data[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

pub fn rd_i32(data: &[u8], at: usize) -> i32 {
    i32::from_le_bytes([data[at], data[at + 1], data[at + 2], data[at + 3]])
}

pub fn cstring(data: &[u8], at: usize, max: usize) -> String {
    let end = at.min(data.len());
    let limit = (at + max).min(data.len());
    let slice = &data[end..limit];
    let len = slice
        .iter()
        .position(|byte| *byte == 0)
        .unwrap_or(slice.len());
    String::from_utf8_lossy(&slice[..len]).into_owned()
}

pub fn fixed_name(bytes: &[u8]) -> String {
    let len = bytes
        .iter()
        .position(|byte| *byte == 0)
        .unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..len]).into_owned()
}
