# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
"""Cases for check.c, one a line, answered by Python's integers.

cases.py <seed> <rounds>: the same seed gives the same lines. A line is the
operation, the limbs its operands take, and the numbers in hex. Operands are
mostly the ones that go wrong: limbs of all ones or all zeros, single bits, and
values next to the modulus.
"""

import math
import random
import sys


def number(rng, limbs):
    """A number of at most `limbs` limbs, seldom a plain random one."""
    kind = rng.randrange(5)
    if kind == 0:
        return rng.getrandbits(64 * limbs)
    if kind == 1:
        value = 0
        for _ in range(limbs):
            value = value << 64 | rng.choice((0, 2**64 - 1, 1, 2**63, rng.getrandbits(64)))
        return value
    if kind == 2:
        return 1 << rng.randrange(64 * limbs)
    if kind == 3:
        return (1 << rng.randrange(1, 64 * limbs + 1)) - 1
    return rng.getrandbits(rng.randrange(1, 64 * limbs + 1))


def odd(rng, limbs):
    """An odd modulus above 1."""
    while True:
        value = number(rng, limbs) | 1
        if value > 1:
            return value


def below(rng, limbs, bound):
    """A number below the bound, often right under it."""
    if rng.randrange(4) == 0:
        return max(0, bound - rng.randrange(1, 4))
    return number(rng, limbs) % bound


def is_prime(value):
    """Miller-Rabin with enough random bases for a test."""
    if value < 2:
        return False
    for small in (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43):
        if value % small == 0:
            return value == small
    rest, twos = value - 1, 0
    while rest % 2 == 0:
        rest, twos = rest // 2, twos + 1
    for _ in range(24):
        x = pow(random.randrange(2, value - 1), rest, value)
        if x in (1, value - 1):
            continue
        for _ in range(twos - 1):
            x = x * x % value
            if x == value - 1:
                break
        else:
            return False
    return True


def emit(name, limbs, *numbers):
    """Print one case."""
    print(name, limbs, *(format(value, "x") for value in numbers))


def arithmetic(rng):
    """Products, quotients, gcds and shifts."""
    na, nb = rng.randrange(1, 40), rng.randrange(1, 40)
    a, b = number(rng, na), number(rng, nb)
    emit("mul", max(na, nb), a, b, a * b)
    emit("sqr", na, a, a * a)
    if b:
        emit("div", max(na, nb), a, b, a // b, a % b)
        # The worst for a quotient digit: a dividend just below q b.
        q = number(rng, na)
        if q and q * b > 0:
            near = q * b - 1
            emit("div", na + nb, near, b, near // b, near % b)
    n = rng.randrange(1, 9)
    a, b, c = number(rng, n), number(rng, n), number(rng, 1)
    c = c or 1
    a, b = a * c or 1, b * c or 1
    emit("gcd", n + 1, a, b, math.gcd(a, b))


def modular(rng):
    """Everything over an odd modulus."""
    n = rng.randrange(1, 34)
    m = odd(rng, n)
    a, b = below(rng, n, m), below(rng, n, m)
    emit("addmod", n, m, a, b, (a + b) % m)
    emit("submod", n, m, a, b, (a - b) % m)
    emit("mulmod", n, m, a, b, a * b % m)
    emit("sqrmod", n, m, a, a * a % m)
    wide = number(rng, 2 * n)
    emit("modn", n, m, wide, wide % m)
    emit("crt", n, m, wide % (m << 64 * n), wide % (m << 64 * n) % m)
    if n < 12:
        e = number(rng, rng.randrange(1, 4))
        emit("power", n, m, a, e, pow(a, e, m))
        invert(n, a, m)
        even = number(rng, n) & ~1
        if even > 1:
            invert(n, (below(rng, n, even) | 1) % even, even)


def invert(n, a, m):
    """An inverse, or 0 where there is none; m = 1 is left out."""
    if (a | m) & 1:
        emit("inv", n, m, a, pow(a, -1, m) if math.gcd(a, m) == 1 else 0)


def primality(rng):
    """Primes, products of two primes, and numbers beside them."""
    bits = rng.randrange(2, 260)
    value = rng.getrandbits(bits) | 1 << (bits - 1) | 1
    while not is_prime(value):
        value += 2
    other = value + 2
    while not is_prime(other):
        other += 2
    for candidate in (value, value * other, value * value, value + 2):
        if candidate > 2:
            emit("prime", (candidate.bit_length() + 63) // 64, candidate, int(is_prime(candidate)))


def signed(rng, limbs):
    """A number of either sign, sometimes 0."""
    return 0 if rng.randrange(12) == 0 else rng.choice((1, -1)) * number(rng, rng.randrange(1, limbs))


def digits(value, radix):
    """The number in a radix, as ccz writes it."""
    text = ""
    rest = abs(value)
    while rest or not text:
        text = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[rest % radix] + text
        rest //= radix
    return "-" * (value < 0) + text


def integers(rng):
    """ccz: any size, either sign."""
    a, b, m = signed(rng, 12), signed(rng, 12), signed(rng, 7)
    word = rng.choice((0, 1, 2**31 - 1, 2**31, 2**32 - 1, rng.getrandbits(32)))
    shift = rng.randrange(300)
    emit("zadd", 0, a, b, 0, a + b)
    emit("zsub", 0, a, b, 0, a - b)
    emit("zmul", 0, a, b, 0, a * b)
    emit("zaddi", 0, a, 0, word, a + word)
    emit("zsubi", 0, a, 0, word, a - word)
    emit("zmuli", 0, a, 0, word, a * word)
    emit("zlsl", 0, a, 0, shift, a << shift)
    emit("zlsr", 0, a, 0, shift, (1 if a >= 0 else -1) * (abs(a) >> shift))
    emit("zcmp", 0, a, b, 0, (a > b) - (a < b))
    emit("zcmp", 0, a, a, 0, 0)
    emit("zcmpi", 0, m, 0, word, (m > word) - (m < word))
    if b:
        sign = 1 if (a >= 0) == (b > 0) else -1
        quotient = sign * (abs(a) // abs(b))
        emit("zquo", 0, a, b, 0, quotient)
        emit("zrem", 0, a, b, 0, a - quotient * b)
    for value in (a, b, m):
        bits = abs(value).bit_length()
        size = 1
        while not -(1 << 8 * size - 1) <= value < 1 << 8 * size - 1:
            size += 1
        twos = (value & -value).bit_length() - 1 if value else 0
        print("zsize 0", format(value, "x"), 0, 0, format(bits << 64 | twos << 32 | size, "x"))
        radix = rng.choice((2, 3, 8, 10, 10, 10, 16, 16, 16, 36, rng.randrange(2, 37)))
        print("zradix 0", format(value, "x"), 0, format(radix, "x"), digits(value, radix))
    if m > 0:
        emit("zmod", 0, a, m, 0, a % m)
        emit("zmulmod", 0, a, b, m, a * b % m)
        e = rng.getrandbits(rng.randrange(1, 90))
        m = m | 1 if m > 1 else 3  # an even modulus and 1 are refused
        emit("zexpmod", 0, a, e, m, pow(a, e, m))


def main():
    """Fixed cases first, then the random ones."""
    rng = random.Random(int(sys.argv[1]))
    print("# SPDX-License-Identifier: BSD-2-Clause")
    print("# Copyright (c) 2026 The GRAPHYX Authors")
    print("# Written by cases.py", *sys.argv[1:3])
    # Carmichael numbers, strong pseudoprimes to the first bases, and a prime
    # p with 2^192 dividing p - 1 nearly: more twos than 64.
    for value in (561, 1105, 2047, 3215031751, 3825123056546413051,
                  318665857834031151167461, 3317044064679887385961981):
        emit("prime", 2, value, 0)
    k = 1
    while not is_prime(k * 2**100 + 1):
        k += 2
    emit("prime", 2, k * 2**100 + 1, 1)
    for exponent in (13, 17, 19, 31, 61, 89, 107, 127, 521, 607, 1279):
        emit("prime", (exponent + 63) // 64, 2**exponent - 1, 1)
    for value in range(3, 2000, 2):
        emit("prime", 1, value, int(is_prime(value)))
    for _ in range(int(sys.argv[2])):
        arithmetic(rng)
        modular(rng)
        integers(rng)
        if rng.randrange(8) == 0:
            primality(rng)


main()
