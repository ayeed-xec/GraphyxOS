// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! OSKext version strings (`OSKextParseVersionString` in libkern). A version is
//! encoded as major (12 decimal digits) + minor (8) + revision (4) + stage (1) +
//! stage level (3), compared as an integer by the kernel.

const MAJOR_MULT: u64 = 1_000_000_000_000;
const MINOR_MULT: u64 = 100_000_000;
const REVISION_MULT: u64 = 10_000;
const STAGE_MULT: u64 = 1_000;

const STAGE_DEVELOPMENT: u64 = 1;
const STAGE_ALPHA: u64 = 3;
const STAGE_BETA: u64 = 5;
const STAGE_CANDIDATE: u64 = 7;
const STAGE_RELEASE: u64 = 9;

fn is_space(byte: u8) -> bool {
    matches!(byte, b' ' | b'\t' | b'\r' | b'\n')
}

fn release_state(byte: u8) -> bool {
    matches!(byte, b'd' | b'a' | b'b' | b'f')
}

fn at(bytes: &[u8], index: usize) -> u8 {
    bytes.get(index).copied().unwrap_or(0)
}

fn stage_for_string(bytes: &[u8], index: &mut usize) -> Option<u64> {
    match at(bytes, *index) {
        b'd' if at(bytes, *index + 1).is_ascii_digit() => {
            *index += 1;
            Some(STAGE_DEVELOPMENT)
        }
        b'a' if at(bytes, *index + 1).is_ascii_digit() => {
            *index += 1;
            Some(STAGE_ALPHA)
        }
        b'b' if at(bytes, *index + 1).is_ascii_digit() => {
            *index += 1;
            Some(STAGE_BETA)
        }
        b'f' if at(bytes, *index + 1).is_ascii_digit() => {
            *index += 1;
            Some(STAGE_CANDIDATE)
        }
        b'f' if at(bytes, *index + 1) == b'c' && at(bytes, *index + 2).is_ascii_digit() => {
            *index += 2;
            Some(STAGE_CANDIDATE)
        }
        _ => None,
    }
}

/// Parses an OSKext version string, returning None where the kernel returns
/// `(OSKextVersion)-1`.
pub fn parse(version: &str) -> Option<u64> {
    parse_with_digits(version, 4)
}

/// Parses a Darwin kernel version string such as `12377.121.6`, which the
/// kernel embeds in its own `com.apple.kpi.*` symbol sets. Its components can
/// have more than the four digits an OSKext version allows.
pub fn parse_kernel_version(version: &str) -> Option<u64> {
    parse_with_digits(version, 12)
}

fn parse_with_digits(version: &str, max_digits: usize) -> Option<u64> {
    let bytes = version.as_bytes();
    if bytes.is_empty() || !bytes[0].is_ascii_digit() {
        return None;
    }
    let mut index = 0usize;
    let mut major = 0u64;
    let mut minor = 0u64;
    let mut revision = 0u64;

    let mut digits = 0usize;
    while digits < max_digits {
        let byte = at(bytes, index);
        if is_space(byte) || byte == 0 {
            return finish(major, minor, revision, STAGE_RELEASE, 0);
        } else if byte.is_ascii_digit() {
            major = major * 10 + (byte - b'0') as u64;
            index += 1;
            digits += 1;
        } else if release_state(byte) {
            return parse_stage(bytes, index, major, minor, revision);
        } else if byte == b'.' {
            index += 1;
            break;
        } else {
            return None;
        }
    }
    if digits == max_digits {
        if at(bytes, index) == b'.' {
            index += 1;
        } else if at(bytes, index).is_ascii_digit() {
            return None;
        }
    }

    digits = 0;
    while digits < max_digits {
        let byte = at(bytes, index);
        if is_space(byte) || byte == 0 {
            return finish(major, minor, revision, STAGE_RELEASE, 0);
        } else if byte.is_ascii_digit() {
            minor = minor * 10 + (byte - b'0') as u64;
            index += 1;
            digits += 1;
        } else if release_state(byte) {
            return parse_stage(bytes, index, major, minor, revision);
        } else if byte == b'.' {
            index += 1;
            break;
        } else {
            return None;
        }
    }
    if digits == max_digits {
        if at(bytes, index) == b'.' {
            index += 1;
        } else if at(bytes, index).is_ascii_digit() {
            return None;
        }
    }

    digits = 0;
    while digits < max_digits {
        let byte = at(bytes, index);
        if is_space(byte) || byte == 0 {
            return finish(major, minor, revision, STAGE_RELEASE, 0);
        } else if byte.is_ascii_digit() {
            revision = revision * 10 + (byte - b'0') as u64;
            index += 1;
            digits += 1;
        } else if release_state(byte) {
            return parse_stage(bytes, index, major, minor, revision);
        } else {
            return None;
        }
    }
    if digits == max_digits {
        if at(bytes, index) == b'.' {
            index += 1;
        } else if at(bytes, index).is_ascii_digit() {
            return None;
        }
    }

    let byte = at(bytes, index);
    if is_space(byte) || byte == 0 {
        return finish(major, minor, revision, STAGE_RELEASE, 0);
    }
    parse_stage(bytes, index, major, minor, revision)
}

fn parse_stage(
    bytes: &[u8],
    mut index: usize,
    major: u64,
    minor: u64,
    revision: u64,
) -> Option<u64> {
    let stage = stage_for_string(bytes, &mut index)?;
    let mut level = 0u64;
    let mut digits = 0usize;
    while digits < 3 {
        let byte = at(bytes, index);
        if is_space(byte) || byte == 0 {
            if digits > 0 {
                return finish(major, minor, revision, stage, level);
            }
            return None;
        } else if byte.is_ascii_digit() {
            level = level * 10 + (byte - b'0') as u64;
            index += 1;
            digits += 1;
        } else {
            return None;
        }
    }
    if digits == 3 && !is_space(at(bytes, index)) && at(bytes, index) != 0 {
        return None;
    }
    if level > 255 {
        return None;
    }
    finish(major, minor, revision, stage, level)
}

fn finish(major: u64, minor: u64, revision: u64, stage: u64, level: u64) -> Option<u64> {
    if stage == STAGE_CANDIDATE && level == 0 {
        return None;
    }
    Some(
        major * MAJOR_MULT
            + minor * MINOR_MULT
            + revision * REVISION_MULT
            + stage * STAGE_MULT
            + level,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_the_kernel_numbering() {
        assert_eq!(parse("1"), parse("1.0.0"));
        assert_eq!(parse("1.2.3"), Some(1_000_200_039_000));
        assert_eq!(parse("8.0.0d0"), Some(8_000_000_001_000));
        assert_eq!(parse("12.3.4b5"), Some(12_000_300_045_005));
        assert_eq!(parse("1.0.0a1"), Some(1_000_000_003_001));
        assert_eq!(parse("1.0.0fc2"), Some(1_000_000_007_002));
        assert_eq!(parse("1.0.0"), Some(1_000_000_009_000));
        assert_eq!(parse("1.0.0d255"), Some(1_000_000_001_255));
    }

    #[test]
    fn parses_darwin_kernel_versions_for_symbol_sets() {
        let expected =
            12377 * MAJOR_MULT + 121 * MINOR_MULT + 6 * REVISION_MULT + STAGE_RELEASE * STAGE_MULT;
        assert_eq!(parse("12377.121.6"), None);
        assert_eq!(parse_kernel_version("12377.121.6"), Some(expected));
        assert_eq!(parse_kernel_version("8.0.0b1"), parse("8.0.0b1"));
        assert_eq!(parse_kernel_version("12377.121.6.5"), None);
    }

    #[test]
    fn refuses_malformed_versions() {
        for bad in [
            "",
            "x",
            "10000.0",
            "1.10000",
            "1.2.3.4",
            "1.0.0d",
            "1.0.0f",
            "1.0.0f0",
            "1.0.0d256",
            "1.0.0d1000",
            "1.0.0z1",
        ] {
            assert_eq!(parse(bad), None, "{bad}");
        }
    }
}
