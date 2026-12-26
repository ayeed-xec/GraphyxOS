#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""Checks xpc_create_from_plist() against Python's plistlib.

cases.py <check program>: random property lists that plistlib writes, in both
formats, and written cases with the answer each must have.
cases.py --corpus: the same lists as the fuzzer's input."""

import datetime
import math
import plistlib
import random
import struct
import subprocess
import sys

EPOCH = datetime.datetime(2001, 1, 1)


def line(value):
    """What check.c prints for the value."""
    if value is None:
        return "none"
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return f"i{value}"
    if isinstance(value, float):
        return "rnan" if math.isnan(value) else "r" + struct.pack(">d", value).hex()
    if isinstance(value, datetime.datetime):
        delta = value - EPOCH
        return f"t{((delta.days * 86400 + delta.seconds) * 10**6 + delta.microseconds) * 1000}"
    if isinstance(value, str):
        return "s" + value.encode().hex()
    if isinstance(value, bytes):
        return "d" + value.hex()
    if isinstance(value, list):
        return "[" + "".join(line(item) + "," for item in value) + "]"
    return "{" + "".join(f"{k.encode().hex()}={line(v)}," for k, v in value.items()) + "}"


def text(rng):
    alphabet = "abcXYZ 019<>&\"';#\t\n" + "é" + "漢" + "😀"
    return "".join(rng.choice(alphabet) for _ in range(rng.choice([0, 1, 5, 14, 15, 16, 40, 300])))


def value(rng, depth):
    kind = rng.randrange(10 if depth < 4 else 7)
    if kind == 0:
        return rng.random() < 0.5
    if kind == 1:
        bits = rng.randrange(1, 64)
        return rng.choice([1, -1]) * rng.getrandbits(bits)
    if kind == 2:
        return rng.choice([rng.random(), rng.uniform(-1e300, 1e300), 0.0, 1e-310, -2.5])
    if kind == 3:
        return EPOCH + datetime.timedelta(seconds=rng.randrange(-9 * 10**9, 9 * 10**9))
    if kind == 4:
        return rng.randbytes(rng.choice([0, 1, 2, 3, 14, 15, 16, 200]))
    if kind in (5, 6):
        return text(rng)
    if kind == 7:
        return [value(rng, depth + 1) for _ in range(rng.choice([0, 1, 3, 20]))]
    return {text(rng): value(rng, depth + 1) for _ in range(rng.choice([0, 1, 3, 20]))}


def xml(body):
    return f'<?xml version="1.0"?><plist version="1.0">{body}</plist>'.encode()


def binary(objects, top=0, offset_size=1, reference_size=1, table=None, count=None):
    out = b"bplist00"
    offsets = []
    for item in objects:
        offsets.append(len(out))
        out += item
    at = len(out) if table is None else table
    out += b"".join(o.to_bytes(offset_size or 1, "big") for o in offsets)
    count = len(objects) if count is None else count
    return out + bytes(6) + bytes([offset_size, reference_size]) + struct.pack(">QQQ", count, top, at)


NONE = None
WRITTEN = [
    # Outside what plistlib writes, and right.
    (b"<true/>", True),
    (xml("<true></true>"), True),
    (xml("<integer> 0x1F </integer>"), 31),
    (xml("<integer>-0x10</integer>"), -16),
    (xml("<integer>+7</integer>"), 7),
    (xml("<integer>-9223372036854775808</integer>"), -(2**63)),
    (xml("<integer>18446744073709551615</integer>"), 2**64 - 1),
    (xml("<string>a<![CDATA[<b>&amp;]]>c</string>"), "a<b>&amp;c"),
    (xml("<string>a<!-- no -->b</string>"), "ab"),
    (xml("<string>&#65;&#x1F600;&quot;&apos;</string>"), 'A😀"\''),
    (xml("<string/>"), ""),
    (xml("<dict/>"), {}),
    (xml("<dict><key/><array/></dict>"), {"": []}),
    (xml("<data> QQ = = </data>"), b"A"),
    (xml("<date>2000-02-29T23:59:59Z</date>"), datetime.datetime(2000, 2, 29, 23, 59, 59)),
    (xml("<real>inf</real>"), math.inf),
    (b'<!DOCTYPE plist [<!ENTITY a ">">]><plist><false/></plist>', False),
    (b"\xef\xbb\xbf<!-- c --><plist><!-- d --><false/><!-- e --></plist>", False),
    (binary([b"\x13" + b"\xff" * 8]), -1),
    (binary([b"\x12" + b"\xff" * 4]), 2**32 - 1),
    (binary([b"\x14" + bytes(8) + b"\xff" * 8]), 2**64 - 1),
    (binary([b"\x22" + struct.pack(">f", 1.5)]), 1.5),
    (binary([b"\x33" + struct.pack(">d", -0.5)]), EPOCH - datetime.timedelta(milliseconds=500)),
    (binary([b"\x62\xd8\x3d\xde\x00"]), "😀"),
    (binary([b"\x72\xc3\xa9"]), "é"),
    (binary([b"\xa2\x01\x01", b"\x09"]), [True, True]),
    # Wrong.
    (binary([b"\x33" + struct.pack(">d", math.nan)]), NONE),
    (binary([b"\x33" + struct.pack(">d", 1e300)]), NONE),
    (b"", NONE),
    (b"bplist00", NONE),
    (b"<plist></plist>", NONE),
    (b"<plist/>", NONE),
    (b"<plist><true/>", NONE),
    (b"<plist><true/><true/></plist>", NONE),
    (xml("<maybe/>"), NONE),
    (xml("<integer></integer>"), NONE),
    (xml("<integer>12a</integer>"), NONE),
    (xml("<integer>0x</integer>"), NONE),
    (xml("<integer>18446744073709551616</integer>"), NONE),
    (xml("<integer>-9223372036854775809</integer>"), NONE),
    (xml("<real>1.5x</real>"), NONE),
    (xml("<real/>"), NONE),
    (xml("<date>2001-02-29T00:00:00Z</date>"), NONE),
    (xml("<date>2001-13-01T00:00:00Z</date>"), NONE),
    (xml("<date>2001-01-01T00:00:00</date>"), NONE),
    (xml("<date>2001</date>"), NONE),
    (xml("<data>QQ!=</data>"), NONE),
    (xml("<data>Q</data>"), NONE),
    (xml("<data>QQ==QQ==</data>"), NONE),
    (xml("<dict><string>a</string><true/></dict>"), NONE),
    (xml("<dict><key>a</key></dict>"), NONE),
    (xml("<array><true/></dict>"), NONE),
    (xml("<string>&none;</string>"), NONE),
    (xml("<string>&#0;</string>"), NONE),
    (xml("<string>&#xD800;</string>"), NONE),
    (xml("<string>&#x110000;</string>"), NONE),
    (xml("<string>a\0b</string>"), NONE),
    (xml("<string>a"), NONE),
    (xml("<array>" * 400 + "</array>" * 400), NONE),
    (b"<!-- <true/>", NONE),
    (binary([b"\xa1\x00"]), NONE),
    (binary([b"\xa1\x05"]), NONE),
    (binary([b"\xaf\x13" + b"\xff" * 8]), NONE),
    (binary([b"\x5f\x13" + b"\xff" * 8]), NONE),
    (binary([b"\x53ab"]), NONE),
    (binary([b"\x53a\0b"]), NONE),
    (binary([b"\x61\xd8\x00"]), NONE),
    (binary([b"\x13\x00"]), NONE),
    (binary([b"\x14" + b"\x01" + bytes(15)]), NONE),
    (binary([b"\xd1\x01\x01", b"\x09"]), NONE),
    (binary([b"\x09"], top=1), NONE),
    (binary([b"\x09"], count=2**61), NONE),
    (binary([b"\x09"], table=2**63), NONE),
    (binary([b"\x09"], table=0), NONE),
    (binary([b"\x09"], offset_size=0), NONE),
    (binary([b"\x09"], reference_size=0), NONE),
    # Thirty levels of an array that holds the next one twice: 2^30 objects.
    (binary([bytes([0xA2, i + 1, i + 1]) for i in range(30)] + [b"\x09"]), NONE),
]


def frame(lists):
    return b"".join(b"%d\n%s" % (len(data), data) for data in lists)


def generated(count, seed):
    rng = random.Random(seed)
    for index in range(count):
        item = value(rng, 0)
        form = plistlib.FMT_BINARY if index % 2 else plistlib.FMT_XML
        yield plistlib.dumps(item, fmt=form, sort_keys=False), item


def main():
    if sys.argv[1] == "--corpus":
        small = [data for data, _ in generated(600, 7) if len(data) < 3000]
        sys.stdout.buffer.write(frame(small + [data for data, _ in WRITTEN]))
        return 0
    cases = WRITTEN + list(generated(4000, 1))
    result = subprocess.run(
        [sys.argv[1], "print"], input=frame(d for d, _ in cases), stdout=subprocess.PIPE, check=False
    )
    lines = result.stdout.decode().splitlines()
    passed = failed = 0
    for index, (data, expected) in enumerate(cases):
        got = lines[index] if index < len(lines) else "nothing"
        if got == line(expected):
            passed += 1
        else:
            failed += 1
            if failed <= 10:
                print(f"FAIL: {data[:150]!r}: {got[:150]} is not {line(expected)[:150]}")
    if result.returncode != 0:
        print(f"FAIL: the program ended with {result.returncode}")
        failed += 1
    print(f"libxpc_plist: {passed} passed, {failed} failed")
    return 1 if failed else 0


sys.exit(main())
