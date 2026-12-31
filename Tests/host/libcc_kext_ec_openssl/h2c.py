# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""Writes h2c.h: hash-to-curve answers from the definitions of RFC 9380.

Nothing here is taken from the library: the map is section 6.6.2 as it stands,
with inversions and branches, where the library has the straight-line version of
appendix F.2. selftest() checks it against appendix J.1.1 of the RFC.
"""

import hashlib

CURVES = {
    256: (2**256 - 2**224 + 2**192 + 2**96 - 1, -10, 128,
          0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B),
    384: (2**384 - 2**128 - 2**96 + 2**32 - 1, -12, 192,
          0xB3312FA7E23EE7E4988E056BE3F82D19181D9C6EFE8141120314088F5013875AC656398D8A2ED19D2A85C8EDD3EC2AEF),
    521: (2**521 - 1, -4, 256,
          0x0051953EB9618E1C9A1F929A21A0B68540EEA2DA725B99B315F3B8B489918EF109E156193951EC7E937B1652C0BD3BB1BF073573DF883D2C34F1EF451FD46B503F00),
}


def expand(name, msg, dst, length):
    """expand_message_xmd, section 5.3.1 and 5.3.3."""
    if len(dst) > 255:
        dst = hashlib.new(name, b"H2C-OVERSIZE-DST-" + dst).digest()
    dst += bytes([len(dst)])
    block = hashlib.new(name).block_size
    first = hashlib.new(name, bytes(block) + msg + length.to_bytes(2, "big") + b"\0" + dst).digest()
    last, out, i = bytes(len(first)), b"", 0
    while len(out) < length:
        i += 1
        last = hashlib.new(name, bytes(a ^ b for a, b in zip(first, last)) + bytes([i]) + dst).digest()
        out += last
    return out[:length]


def sswu(u, p, z, b):
    """The simplified SWU map of section 6.6.2, with A = -3."""
    a = p - 3
    t = (z * z * pow(u, 4, p) + z * u * u) % p
    x = b * pow(z * a, -1, p) % p if t == 0 else -b * pow(a, -1, p) * (1 + pow(t, -1, p)) % p
    side = (x**3 + a * x + b) % p
    if pow(side, (p - 1) // 2, p) not in (0, 1):
        x = z * u * u * x % p
        side = (x**3 + a * x + b) % p
    y = pow(side, (p + 1) // 4, p)
    assert y * y % p == side
    return (x, y if y % 2 == u % 2 else p - y)


def add(one, two, p):
    """Affine addition of points that are not each other's negative."""
    if one == two:
        slope = (3 * one[0] ** 2 - 3) * pow(2 * one[1], -1, p) % p
    else:
        slope = (two[1] - one[1]) * pow(two[0] - one[0], -1, p) % p
    x = (slope * slope - one[0] - two[0]) % p
    return (x, (slope * (one[0] - x) - one[1]) % p)


def hash_to_curve(bits, name, msg, dst):
    """Section 3, the uniform encoding, as x and y."""
    p, z, k, b = CURVES[bits]
    size = (bits + k + 7) // 8
    uniform = expand(name, msg, dst, 2 * size)
    u = [int.from_bytes(uniform[i * size:(i + 1) * size], "big") % p for i in range(2)]
    x, y = add(sswu(u[0], p, z, b), sswu(u[1], p, z, b), p)
    size = (bits + 7) // 8
    return x.to_bytes(size, "big") + y.to_bytes(size, "big")


def selftest():
    """The message "abc" of appendix J.1.1."""
    answer = hash_to_curve(256, "sha256", b"abc", b"QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_")
    assert answer.hex() == ("0bb8b87485551aa43ed54f009230450b492fead5f1cc91658775dac4a3388a0f"
                            "5c41b3d0731a27a7b14bc0bf0ccded2d8751f83493404c84a88e71ffd424212e")


def main():
    """h2c.h on the standard output."""
    selftest()
    print("/* SPDX-License-Identifier: BSD-2-Clause */")
    print("/* Copyright (c) 2026 The GRAPHYX Authors */\n")
    print("/* Written by h2c.py. A message is `msg_len` times 'q', a tag `dst_len` times 'D'. */\n")
    print("static const struct {")
    print("    const struct cch2c_info *info;\n    size_t msg_len;\n    size_t dst_len;\n    const char *xy;")
    print("} h2c_answers[] = {")
    for bits, name in ((256, "sha256"), (384, "sha384"), (384, "sha512"), (521, "sha512")):
        for msg_len, dst_len in ((0, 1), (3, 44), (127, 255), (128, 256), (600, 700)):
            answer = hash_to_curve(bits, name, b"q" * msg_len, b"D" * dst_len).hex()
            print(f"    {{&cch2c_p{bits}_{name}_sswu_ro_info, {msg_len}, {dst_len},")
            for i in range(0, len(answer), 88):
                print(f'     "{answer[i:i + 88]}"' + ("" if i + 88 < len(answer) else "},"))
    print("};")


main()
