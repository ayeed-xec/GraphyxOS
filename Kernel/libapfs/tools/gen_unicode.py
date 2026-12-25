#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

import argparse
from pathlib import Path


def parse_ucd(ucd_dir):
    ccc = {}
    decomp = {}
    for line in (ucd_dir / "UnicodeData.txt").read_text(encoding="utf-8").splitlines():
        fields = line.split(";")
        if len(fields) < 6:
            continue
        cp = int(fields[0], 16)
        if fields[3] != "0":
            ccc[cp] = int(fields[3])
        if fields[5] and not fields[5].startswith("<"):
            decomp[cp] = [int(x, 16) for x in fields[5].split()]
    fold = {}
    for line in (ucd_dir / "CaseFolding.txt").read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        fields = [x.strip() for x in line.split(";")]
        if len(fields) < 3 or fields[1] not in ("C", "F"):
            continue
        cp = int(fields[0], 16)
        mapping = [int(x, 16) for x in fields[2].split()]
        if cp in fold and fold[cp] != mapping:
            raise SystemExit(f"conflicting case folding for U+{cp:04X}")
        fold[cp] = mapping
    return ccc, decomp, fold


def full_nfd(cp, decomp, memo, stack):
    if 0xAC00 <= cp <= 0xD7A3:
        s = cp - 0xAC00
        out = [0x1100 + s // 588, 0x1161 + (s % 588) // 28]
        if s % 28:
            out.append(0x11A7 + s % 28)
        return out
    if cp in memo:
        return memo[cp]
    if cp not in decomp:
        return [cp]
    if cp in stack:
        raise SystemExit(f"cyclic decomposition U+{cp:04X}")
    out = []
    stack.add(cp)
    for part in decomp[cp]:
        out.extend(full_nfd(part, decomp, memo, stack))
    stack.remove(cp)
    memo[cp] = out
    return out


def build_sequences(mapping):
    entries = []
    pool = []
    for cp in sorted(mapping):
        seq = mapping[cp]
        if not seq or len(seq) > 255:
            raise SystemExit(f"bad sequence length for U+{cp:04X}")
        entries.append((cp, len(pool), len(seq)))
        pool.extend(seq)
    return entries, pool


def build_ccc_ranges(ccc):
    ranges = []
    for cp in sorted(ccc):
        val = ccc[cp]
        if ranges and ranges[-1][1] + 1 == cp and ranges[-1][2] == val:
            ranges[-1] = (ranges[-1][0], cp, val)
        else:
            ranges.append((cp, cp, val))
    return ranges


def emit_array(name, values, ctype, per_line=8):
    lines = [f"static const {ctype} {name}[] = {{"]
    for i in range(0, len(values), per_line):
        chunk = ", ".join(values[i : i + per_line])
        lines.append(f"    {chunk},")
    lines.append("};")
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ucd", required=True, type=Path)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out-dir", required=True, type=Path)
    args = ap.parse_args()
    ccc, decomp, fold = parse_ucd(args.ucd)
    memo = {}
    nfd_map = {cp: full_nfd(cp, decomp, memo, set()) for cp in decomp}
    nfd_entries, nfd_pool = build_sequences(nfd_map)
    fold_entries, fold_pool = build_sequences(fold)
    ccc_ranges = build_ccc_ranges(ccc)
    out = args.out_dir
    out.mkdir(parents=True, exist_ok=True)
    header = f"""/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef APFS_UNICODE_TABLES_H
#define APFS_UNICODE_TABLES_H

#include <stddef.h>
#include <stdint.h>

#define APFS_UNICODE_VERSION "{args.version}"

struct apfs_unicode_seq {{
    const uint32_t *cp;
    uint32_t len;
}};

uint8_t apfs_unicode_ccc(uint32_t cp);
int apfs_unicode_nfd(uint32_t cp, struct apfs_unicode_seq *out);
int apfs_unicode_fold(uint32_t cp, struct apfs_unicode_seq *out);

#endif
"""
    (out / "unicode_tables.h").write_text(header, encoding="utf-8")
    c_lines = [
        f"/* SPDX-License-Identifier: Unicode-3.0 */",
        f"/* Generated from Unicode Character Database {args.version} (UnicodeData.txt, CaseFolding.txt). */",
        "",
        "#include \"unicode_tables.h\"",
        "",
        "struct apfs_unicode_entry {",
        "    uint32_t cp;",
        "    uint32_t offset;",
        "    uint32_t len;",
        "};",
        "",
        "struct apfs_unicode_ccc_range {",
        "    uint32_t lo;",
        "    uint32_t hi;",
        "    uint8_t ccc;",
        "};",
        "",
    ]
    c_lines += emit_array("apfs_nfd_pool_data", [f"0x{x:04x}u" for x in nfd_pool], "uint32_t")
    c_lines.append("")
    c_lines += emit_array(
        "apfs_nfd_map_data",
        [f"{{0x{cp:04x}u, {off}u, {ln}u}}" for cp, off, ln in nfd_entries],
        "struct apfs_unicode_entry",
        per_line=4,
    )
    c_lines.append("")
    c_lines += emit_array("apfs_fold_pool_data", [f"0x{x:04x}u" for x in fold_pool], "uint32_t")
    c_lines.append("")
    c_lines += emit_array(
        "apfs_fold_map_data",
        [f"{{0x{cp:04x}u, {off}u, {ln}u}}" for cp, off, ln in fold_entries],
        "struct apfs_unicode_entry",
        per_line=4,
    )
    c_lines.append("")
    c_lines += emit_array(
        "apfs_ccc_data",
        [f"{{0x{lo:04x}u, 0x{hi:04x}u, {val}u}}" for lo, hi, val in ccc_ranges],
        "struct apfs_unicode_ccc_range",
        per_line=3,
    )
    c_lines += [
        "",
        "uint8_t apfs_unicode_ccc(uint32_t cp)",
        "{",
        "    size_t lo = 0;",
        "    size_t hi = sizeof(apfs_ccc_data) / sizeof(apfs_ccc_data[0]);",
        "    while (lo < hi) {",
        "        size_t mid = lo + (hi - lo) / 2;",
        "        if (cp < apfs_ccc_data[mid].lo) {",
        "            hi = mid;",
        "        } else if (cp > apfs_ccc_data[mid].hi) {",
        "            lo = mid + 1;",
        "        } else {",
        "            return apfs_ccc_data[mid].ccc;",
        "        }",
        "    }",
        "    return 0;",
        "}",
        "",
        "static int lookup(const struct apfs_unicode_entry *table, size_t n,",
        "                  const uint32_t *pool, uint32_t cp,",
        "                  struct apfs_unicode_seq *out)",
        "{",
        "    size_t lo = 0;",
        "    size_t hi = n;",
        "    while (lo < hi) {",
        "        size_t mid = lo + (hi - lo) / 2;",
        "        if (cp < table[mid].cp) {",
        "            hi = mid;",
        "        } else if (cp > table[mid].cp) {",
        "            lo = mid + 1;",
        "        } else {",
        "            if (out != NULL) {",
        "                out->cp = pool + table[mid].offset;",
        "                out->len = table[mid].len;",
        "            }",
        "            return 1;",
        "        }",
        "    }",
        "    return 0;",
        "}",
        "",
        "int apfs_unicode_nfd(uint32_t cp, struct apfs_unicode_seq *out)",
        "{",
        "    return lookup(apfs_nfd_map_data,",
        "                  sizeof(apfs_nfd_map_data) / sizeof(apfs_nfd_map_data[0]),",
        "                  apfs_nfd_pool_data, cp, out);",
        "}",
        "",
        "int apfs_unicode_fold(uint32_t cp, struct apfs_unicode_seq *out)",
        "{",
        "    return lookup(apfs_fold_map_data,",
        "                  sizeof(apfs_fold_map_data) / sizeof(apfs_fold_map_data[0]),",
        "                  apfs_fold_pool_data, cp, out);",
        "}",
        "",
    ]
    (out / "unicode_tables.c").write_text("\n".join(c_lines), encoding="utf-8")
    print(f"unicode {args.version}: nfd={len(nfd_entries)} fold={len(fold_entries)} ccc={len(ccc_ranges)}")


if __name__ == "__main__":
    main()
