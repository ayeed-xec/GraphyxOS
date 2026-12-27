// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

//! `forge locale`: the whole of /usr/share/locale/en_US.UTF-8 (ADR-195).
//!
//! `setlocale(LC_ALL, ...)` takes a name only when all six categories load, so
//! a locale directory with LC_CTYPE alone leaves the caller in the C locale.
//! LC_CTYPE is the table of `forge ctype`. LC_MESSAGES, LC_MONETARY, LC_NUMERIC
//! and LC_TIME are text, one field of Libc's `struct lc_*_T` per line
//! (locale/FreeBSD/l*.h, stdtime/FreeBSD/timelocal.h). LC_COLLATE is the
//! "DARWIN 1.0" table of locale/FreeBSD/collate.h and orders by code point.

use std::path::Path;

const MONTHS: [&str; 12] = [
    "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
];
const DAYS: [&str; 7] = [
    "Sunday",
    "Monday",
    "Tuesday",
    "Wednesday",
    "Thursday",
    "Friday",
    "Saturday",
];

fn lines(fields: &[&str]) -> Vec<u8> {
    let mut text = fields.join("\n");
    text.push('\n');
    text.into_bytes()
}

fn time() -> Vec<u8> {
    let mut fields: Vec<&str> = Vec::new();
    fields.extend(MONTHS.iter().map(|name| &name[..3]));
    fields.extend(MONTHS);
    fields.extend(DAYS.iter().map(|name| &name[..3]));
    fields.extend(DAYS);
    fields.extend([
        "%H:%M:%S",          // X_fmt
        "%m/%d/%Y",          // x_fmt
        "%a %b %e %X %Y",    // c_fmt
        "AM",                // am
        "PM",                // pm
        "%a %b %e %X %Z %Y", // date_fmt
    ]);
    fields.extend(MONTHS); // alt_month, the standalone forms
    fields.extend(["md", "%I:%M:%S %p"]); // md_order, ampm_fmt
    lines(&fields)
}

fn monetary() -> Vec<u8> {
    lines(&[
        "USD ", // int_curr_symbol
        "$",    // currency_symbol
        ".",    // mon_decimal_point
        ",",    // mon_thousands_sep
        "3;3",  // mon_grouping
        "",     // positive_sign
        "-",    // negative_sign
        "2",    // int_frac_digits
        "2",    // frac_digits
        "1",    // p_cs_precedes
        "0",    // p_sep_by_space
        "1",    // n_cs_precedes
        "0",    // n_sep_by_space
        "1",    // p_sign_posn
        "1",    // n_sign_posn
    ])
}

/// One weight a character, its code point plus one: 0 ends a string. The table
/// covers the first 256; a negative `undef_pri` gives the rest the same rule.
fn collate() -> Vec<u8> {
    const WEIGHTS: usize = 10; // COLL_WEIGHTS_MAX
    const FORWARD: u8 = 1; // DIRECTIVE_FORWARD
    let mut out = b"DARWIN 1.0\n\0".to_vec();
    out.extend([0; 12]); // the version of the definition
    out.push(1); // directive_count
    out.push(FORWARD);
    out.extend([0; WEIGHTS - 1]);
    out.push(1); // chain_max_len
    let mut words = vec![0i32; 3 * WEIGHTS + 3];
    words[0] = 257; // pri_count[0]
    words[2 * WEIGHTS + 3] = -1; // undef_pri[0]
    for c in 0..256 {
        words.push(c + 1);
        words.extend([0; WEIGHTS - 1]);
    }
    for word in words {
        out.extend(word.to_le_bytes());
    }
    out
}

pub fn run(out: &str, unicode_data: &str, east_asian: &str, emoji: &str) -> Result<(), String> {
    let dir = Path::new(out);
    let path = |name: &str| dir.join(name).to_string_lossy().into_owned();
    crate::ctype::run(&path("LC_CTYPE"), unicode_data, east_asian, emoji)?;
    let files = [
        ("LC_COLLATE", collate()),
        (
            "LC_MESSAGES/LC_MESSAGES",
            lines(&["^[yY].*", "^[nN].*", "yes", "no"]),
        ),
        ("LC_MONETARY", monetary()),
        ("LC_NUMERIC", lines(&[".", ",", "3;3"])),
        ("LC_TIME", time()),
    ];
    std::fs::create_dir_all(dir.join("LC_MESSAGES"))
        .map_err(|e| format!("error: locale: create {out}: {e}"))?;
    for (name, bytes) in files {
        let file = dir.join(name);
        if !std::fs::read(&file).is_ok_and(|old| old == bytes) {
            std::fs::write(&file, bytes)
                .map_err(|e| format!("error: locale: write {}: {e}", file.display()))?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn count(bytes: &[u8]) -> usize {
        assert_eq!(bytes.last(), Some(&b'\n'), "Libc wants a last newline");
        bytes.iter().filter(|b| **b == b'\n').count()
    }

    #[test]
    fn text_categories_have_every_field_libc_reads() {
        assert_eq!(count(&time()), 12 + 12 + 7 + 7 + 6 + 12 + 2);
        assert_eq!(count(&monetary()), 15);
    }

    #[test]
    fn collate_table_has_the_size_libc_checks() {
        let table = collate();
        // Two 12-byte versions, collate_info_t, then 256 collate_char_t.
        assert_eq!(table.len(), 24 + 12 + 33 * 4 + 256 * 40);
        let word = |at: usize| i32::from_le_bytes(table[at..at + 4].try_into().unwrap());
        assert_eq!(word(24 + 12 + 23 * 4), -1, "undef_pri");
        assert_eq!(
            word(24 + 12 + 33 * 4 + 40 * 0x61),
            0x62,
            "the weight of 'a'"
        );
    }
}
