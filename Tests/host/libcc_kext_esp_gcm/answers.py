#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""Writes answers.h: the packets an RFC 4106 and RFC 4543 sender produces for the
security associations of check.c, by PyCryptodome and by OpenSSL (through the
cryptography module). The two have to agree or the script stops.

    python3 answers.py > <a new file>      # then compare with answers.h

The suite itself needs neither: it reads answers.h.
"""

import hashlib

from Crypto.Cipher import AES
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

PACKETS = 600
SALT = bytes([0xCA, 0xFE, 0xBA, 0xBE])
# 0x10 packets below a carry into the fifth byte of the IV.
START = 0x01020304FFFFFFF0


def packet(key, gmac, number):
    iv = ((START + number) % 2**64).to_bytes(8, "big")
    header = bytes([0, 0, 0x10, 0x01]) + number.to_bytes(4, "big")
    size = (number * 37) % 1500 + 1
    payload = bytes((number + 7 * i) & 0xFF for i in range(size))
    if gmac:
        aad, text = header + iv + payload, b""
    else:
        aad, text = header, payload

    cipher = AES.new(key, AES.MODE_GCM, nonce=SALT + iv)
    cipher.update(aad)
    body, tag = cipher.encrypt_and_digest(text)
    if AESGCM(key).encrypt(SALT + iv, text, aad) != body + tag:
        raise SystemExit("PyCryptodome and OpenSSL differ")
    return iv + (payload if gmac else body) + tag


def main():
    print("/* SPDX-License-Identifier: BSD-2-Clause */")
    print("/* Copyright (c) 2026 The GRAPHYX Authors */")
    print()
    print("/* Written by answers.py: SHA-256 of every packet of an association in turn,")
    print(" * each as IV, body and tag. */")
    print()
    print("// clang-format off")
    print("static const struct answer answers[] = {")
    for gmac in (0, 1):
        for size in (16, 24, 32):
            key = bytes(range(1, size + 1))
            whole = hashlib.sha256()
            for number in range(1, PACKETS + 1):
                whole.update(packet(key, gmac, number))
            row = ", ".join("0x%02x" % b for b in whole.digest())
            print("    {%d, %d, {%s}}," % (gmac, size, row))
    print("};")
    print("// clang-format on")


main()
