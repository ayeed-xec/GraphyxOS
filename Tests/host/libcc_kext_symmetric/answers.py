#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""Writes answers.h: what other implementations say every cipher and mode of
CommonCrypto's table answers for the messages of sweep() in bridge.c.

    python3 answers.py > <a new file>      # then compare with answers.h
    python3 answers.py --seed N            # a digest list for SWEEP_SEED=N

PyCryptodome computes each message. Wherever OpenSSL has the mode too, loaded
here through ctypes with its legacy provider, the two have to agree or the
script stops. The suite itself needs neither: it reads answers.h.
"""

import ctypes
import ctypes.util
import hashlib
import sys

from Crypto.Cipher import AES, ARC2, ARC4, CAST, DES, DES3, Blowfish
from Crypto.Util import Counter

MASK = (1 << 64) - 1
STREAM_LENGTHS = list(range(0, 50)) + [63, 64, 65, 127, 128, 129, 255, 256, 257, 1000, 4111]
BLOCK_COUNTS = list(range(0, 20)) + [31, 32, 33, 64, 65, 256]
XTS_LENGTHS = list(range(16, 66)) + [127, 128, 129, 143, 255, 256, 257, 511, 512, 4096, 4111]


class Generator:
    """xorshift64, as in bridge.c."""

    def __init__(self, seed):
        self.state = seed

    def bytes(self, count):
        out = bytearray()
        for _ in range(count):
            s = self.state
            s ^= (s << 13) & MASK
            s ^= s >> 7
            s ^= (s << 17) & MASK
            self.state = s
            out.append((s >> 32) & 0xFF)
        return bytes(out)

    def below(self, limit):
        return int.from_bytes(self.bytes(2), "big") % limit


class OpenSSL:
    def __init__(self):
        self.lib = lib = ctypes.CDLL(ctypes.util.find_library("crypto"))
        for name in ("EVP_CIPHER_fetch", "EVP_CIPHER_CTX_new", "OSSL_PROVIDER_load"):
            getattr(lib, name).restype = ctypes.c_void_p
        for name in ("default", "legacy"):
            if not lib.OSSL_PROVIDER_load(None, name.encode()):
                raise SystemExit("OpenSSL has no %s provider" % name)

    def encrypt(self, name, key, iv, data):
        lib = self.lib
        cipher = lib.EVP_CIPHER_fetch(None, name.encode(), None)
        if not cipher:
            raise SystemExit("OpenSSL has no " + name)
        ctx = ctypes.c_void_p(lib.EVP_CIPHER_CTX_new())
        out = ctypes.create_string_buffer(len(data) + 64)
        moved, last = ctypes.c_int(0), ctypes.c_int(0)
        good = lib.EVP_EncryptInit_ex(ctx, ctypes.c_void_p(cipher), None, None, None)
        good &= lib.EVP_CIPHER_CTX_set_key_length(ctx, len(key))
        if name.startswith("RC2"):
            lib.EVP_CIPHER_CTX_ctrl(ctx, 3, len(key) * 8, None)  # EVP_CTRL_SET_RC2_KEY_BITS
        good &= lib.EVP_EncryptInit_ex(ctx, None, None, key, iv)
        lib.EVP_CIPHER_CTX_set_padding(ctx, 0)
        good &= lib.EVP_EncryptUpdate(ctx, out, ctypes.byref(moved), data, len(data))
        good &= lib.EVP_EncryptFinal_ex(ctx, ctypes.byref(out, moved.value), ctypes.byref(last))
        lib.EVP_CIPHER_CTX_free(ctx)
        lib.EVP_CIPHER_free(ctypes.c_void_p(cipher))
        if good != 1:
            raise SystemExit("OpenSSL refused " + name)
        return out.raw[: moved.value + last.value]


# name, PyCryptodome module, block, key lengths, OpenSSL prefix, its modes
CIPHERS = [
    ("AES", AES, 16, (16, 24, 32), "AES-%d", ("ECB", "CBC", "CFB", "CFB8", "OFB", "CTR")),
    ("DES", DES, 8, (8,), "DES", ("ECB", "CBC", "CFB", "CFB8", "OFB")),
    ("3DES", DES3, 8, (24,), "DES-EDE3", ("ECB", "CBC", "CFB", "CFB8", "OFB")),
    ("CAST", CAST, 8, (5, 8, 10, 13, 16), "CAST5", ("ECB", "CBC", "CFB", "OFB")),
    ("RC2", ARC2, 8, (5, 8, 13, 16, 63, 128), "RC2", ("ECB", "CBC", "CFB", "OFB")),
    ("BLOWFISH", Blowfish, 8, (4, 8, 16, 29, 56), "BF", ("ECB", "CBC", "CFB", "OFB")),
]


def pycryptodome(module, mode, key, iv, data, block):
    more = {"effective_keylen": len(key) * 8} if module is ARC2 else {}
    if mode == "ECB":
        return module.new(key, module.MODE_ECB, **more).encrypt(data)
    if mode == "CBC":
        return module.new(key, module.MODE_CBC, iv, **more).encrypt(data)
    if mode == "OFB":
        return module.new(key, module.MODE_OFB, iv, **more).encrypt(data)
    if mode == "CFB8":
        return module.new(key, module.MODE_CFB, iv, segment_size=8, **more).encrypt(data)
    if mode == "CFB":
        # Whole segments only, so a short last one is filled and cut.
        fill = -len(data) % block
        whole = module.new(key, module.MODE_CFB, iv, segment_size=8 * block, **more)
        return whole.encrypt(data + bytes(fill))[: len(data)]
    # The counter is the last 64 bits and wraps without a carry.
    counter = Counter.new(64, prefix=iv[:-8], initial_value=int.from_bytes(iv[-8:], "big"))
    head = ((1 << 64) - int.from_bytes(iv[-8:], "big")) * block
    if head < len(data):
        after = iv[:-8] + bytes(8)
        return pycryptodome(module, mode, key, iv, data[:head], block) + pycryptodome(
            module, mode, key, after, data[head:], block
        )
    return module.new(key, module.MODE_CTR, counter=counter, **more).encrypt(data)


def main():
    seed = 1
    if sys.argv[1:2] == ["--seed"]:
        seed = int(sys.argv[2])
    openssl = OpenSSL()
    rows = []
    compared = messages = 0

    def row(cipher, mode, key_len, messages_of):
        g = Generator(seed * 0x9E3779B97F4A7C15 & MASK)
        digest = hashlib.sha256()
        for out in messages_of(g):
            digest.update(out)
        rows.append((cipher, mode, key_len, digest.hexdigest()))

    def same(what, a, b):
        nonlocal compared
        compared += 1
        if a != b:
            raise SystemExit("PyCryptodome and OpenSSL differ: " + what)

    for name, module, block, key_lengths, prefix, theirs in CIPHERS:
        for mode in ("ECB", "CBC", "CFB", "CFB8", "CTR", "OFB"):
            for key_len in key_lengths:

                def run(g):
                    nonlocal messages
                    lengths = STREAM_LENGTHS
                    if mode in ("ECB", "CBC"):
                        lengths = [n * block for n in BLOCK_COUNTS]
                    for i, length in enumerate(lengths):
                        key, iv, data = g.bytes(key_len), g.bytes(block), g.bytes(length)
                        if mode == "CTR" and i % 2 == 1:
                            iv = iv[:-8] + b"\xff" * 7 + iv[-1:]
                        out = pycryptodome(module, mode, key, iv, data, block)
                        carries = int.from_bytes(iv[-8:], "big") + length // block >= MASK
                        if mode in theirs and not (mode == "CTR" and carries):
                            their = (prefix % (key_len * 8) if name == "AES" else prefix) + "-" + mode
                            use_iv = None if mode == "ECB" else iv
                            same(their, out, openssl.encrypt(their, key, use_iv, data))
                        messages += 1
                        yield out

                row(name, mode, key_len, run)

    for key_len in (1, 5, 16, 256, 512):

        def rc4(g):
            nonlocal messages
            for length in STREAM_LENGTHS:
                key, data = g.bytes(key_len), g.bytes(length)
                # The key schedule reads 256 bytes at most.
                out = ARC4.new(key[:256]).encrypt(data)
                same("RC4", out, openssl.encrypt("RC4", key[:256], None, data))
                messages += 1
                yield out

        row("RC4", "OFB", key_len, rc4)

    for key_len in (16, 32):

        def xts(g):
            # PyCryptodome has no XTS: the definition over its ECB, IEEE 1619
            # section 5, against OpenSSL.
            nonlocal messages
            for length in XTS_LENGTHS:
                key, tweak_key = g.bytes(key_len), g.bytes(key_len)
                iv, data = g.bytes(16), g.bytes(length)
                ecb = AES.new(key, AES.MODE_ECB)
                tweak = int.from_bytes(AES.new(tweak_key, AES.MODE_ECB).encrypt(iv), "little")
                blocks = []
                tail = length % 16

                def one(p, t):
                    pad = t.to_bytes(16, "little")
                    c = ecb.encrypt(bytes(x ^ y for x, y in zip(p, pad)))
                    return bytes(x ^ y for x, y in zip(c, pad))

                for at in range(0, length - tail, 16):
                    blocks.append(one(data[at : at + 16], tweak))
                    tweak = (tweak << 1) ^ (0x87 | 1 << 128 if tweak >> 127 else 0)
                if tail:
                    last = blocks.pop()
                    blocks += [one(data[-tail:] + last[tail:], tweak), last[:tail]]
                out = b"".join(blocks)
                same("XTS", out, openssl.encrypt("AES-%d-XTS" % (key_len * 8), key + tweak_key, iv, data))
                messages += 1
                yield out

        row("AES", "XTS", key_len, xts)

    from cryptography.hazmat.primitives.ciphers.aead import AESCCM, AESGCM

    for key_len in (16, 24, 32):

        def gcm(g):
            nonlocal messages
            for i, length in enumerate(STREAM_LENGTHS):
                key, iv = g.bytes(key_len), g.bytes(12 if i % 2 == 0 else 1 + g.below(64))
                aad, data = g.bytes(g.below(70)), g.bytes(length)
                c = AES.new(key, AES.MODE_GCM, nonce=iv, mac_len=16)
                c.update(aad)
                text, tag = c.encrypt_and_digest(data)
                if len(iv) >= 8:
                    same("GCM", text + tag, AESGCM(key).encrypt(iv, data, aad))
                messages += 1
                yield text + tag

        row("AES", "GCM", key_len, gcm)

        def ccm(g):
            nonlocal messages
            for i, length in enumerate(STREAM_LENGTHS):
                nonce_len, tag_len = 7 + i % 7, 4 + 2 * (i // 7 % 7)
                key, iv = g.bytes(key_len), g.bytes(nonce_len)
                aad = g.bytes(65300 if length == 1000 else g.below(70))
                data = g.bytes(length)
                c = AES.new(key, AES.MODE_CCM, nonce=iv, mac_len=tag_len)
                c.update(aad)
                text, tag = c.encrypt_and_digest(data)
                same("CCM", text + tag, AESCCM(key, tag_len).encrypt(iv, data, aad))
                messages += 1
                yield text + tag

        row("AES", "CCM", key_len, ccm)

    print("/* SPDX-License-Identifier: BSD-2-Clause */")
    print("/* Copyright (c) 2026 The GRAPHYX Authors */\n")
    print("/* Written by answers.py: SHA-256 over the ciphertexts of one sweep each. */\n")
    print("// clang-format off\nstatic const struct answer answers[] = {")
    for cipher, mode, key_len, digest in rows:
        print('    {"%s", "%s", %d, "%s"},' % (cipher, mode, key_len, digest))
    print("};\n// clang-format on")
    print(
        "%d rows, %d messages, %d of them also by OpenSSL" % (len(rows), messages, compared),
        file=sys.stderr,
    )


main()
