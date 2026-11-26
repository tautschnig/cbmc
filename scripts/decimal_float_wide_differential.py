#!/usr/bin/env python3
"""Differential tests of conversions between _Decimal128 and wide binary
floating-point formats (binary128 and x87 extended precision).

An exact oracle (rational arithmetic) computes the correctly rounded results
in the five decimal rounding modes of libgcc (__dfp_set_round), with the
conventions of libgcc for the exponents of exact results and for NaN
payloads; the script compares it with libgcc (a native program) and with
CBMC.

  decimal_float_wide_differential.py generate --seed N --count N --out DIR
      writes DIR/cases.txt: one case per line, "op format rm input", where op
      is b2d (binary to _Decimal128) or d2b, format is binary128 or x87, rm
      is the decimal rounding mode (0 to nearest even, 1 downward, 2 upward,
      3 toward zero, 4 to nearest away), input is the bit pattern in hex;
      and DIR/oracle.txt, the oracle's results
  decimal_float_wide_differential.py native --out DIR [--cc CC] [--run CMD]
      [--formats binary128,x87]
      compiles a program that computes libgcc's results and runs it (with
      the prefix CMD, e.g., an emulator), which gives DIR/native.txt, and
      lists the cases where libgcc differs from the oracle
  decimal_float_wide_differential.py cbmc --out DIR --cbmc PATH [--jobs N]
      [--per-file N] [--formats binary128]
      runs CBMC on the cases, the operands chosen by a nondeterministic index
      (so that the solver computes the results), and checks the oracle's
      results
  decimal_float_wide_differential.py regression --out DIR --dest TESTDIR
      [--random N] [--group-size N] [--specials-stride N]
      writes a regression test with the oracle's results for binary128
      (_Float128): every N-th edge case and a sample of the random ones
  decimal_float_wide_differential.py unit --out DIR --test FILE
      [--formats x87] [--random N]
      replaces the cases of the unit test FILE (between its markers)

On the binary side, x87 numbers are the 80-bit patterns (with the explicit
integer bit); pseudo-denormals have the value of the denormal formula,
pseudo-infinities and pseudo-NaNs are infinities and NaNs, as in libgcc's
unpacking (unnormals, which x87 hardware rejects, are not generated).

Semantics (those of libgcc): binary to decimal: an exact result has the
exponent closest to 0; an inexact one has 34 digits; NaNs keep the sign and
the most significant bits of the payload (zero if the result would not be
canonical), quieted. Decimal to binary: IEEE 754 rounding to the binary
format, with subnormal results and overflow (to infinity or the largest
finite number, by rounding mode); NaNs keep the sign and the most significant
bits of the payload, quieted. Both directions round according to the decimal
rounding mode.
"""

import argparse
import concurrent.futures
import os
import random
import re
import subprocess
import sys
import tempfile
from fractions import Fraction

sys.set_int_max_str_digits(0)

P_DEC = 34
BIAS_DEC = 6176
Q_MIN, Q_MAX = -6176, 6111
DEC_PAYLOAD_BITS = 110

BINARY = {
    # name: (width, precision P, exponent bits, explicit integer bit)
    'binary128': (128, 113, 15, False),
    'x87': (80, 64, 15, True),
}

RM_NAMES = ['nearest', 'downward', 'upward', 'toward zero', 'nearest away']


# --------------------------------------------------------------------------
# _Decimal128 (BID)

def d128_encode(sign, c, q):
    assert 0 <= c < 10 ** P_DEC and Q_MIN <= q <= Q_MAX
    return (sign << 127) | ((q + BIAS_DEC) << 113) | c


def d128_nan(sign, payload, signalling=False):
    return (sign << 127) | (0x1f << 122) | (int(signalling) << 121) | payload


def d128_inf(sign):
    return (sign << 127) | (0x1e << 122)


def d128_decode(bits):
    """('nan', sign, payload) | ('inf', sign) | ('fin', sign, c, q)"""
    sign = bits >> 127
    comb = (bits >> 122) & 0x1f
    if comb == 0x1f:
        payload = bits & ((1 << DEC_PAYLOAD_BITS) - 1)
        if payload >= 10 ** (P_DEC - 1):
            payload = 0
        return ('nan', sign, payload)
    if comb == 0x1e:
        return ('inf', sign)
    if (bits >> 125) & 3 == 3:
        q = ((bits >> 111) & 0x3fff) - BIAS_DEC
        c = (1 << 113) + (bits & ((1 << 111) - 1))
    else:
        q = ((bits >> 113) & 0x3fff) - BIAS_DEC
        c = bits & ((1 << 113) - 1)
    if c >= 10 ** P_DEC:
        c = 0
    return ('fin', sign, c, q)


# --------------------------------------------------------------------------
# binary formats

def bin_params(fmt):
    width, precision, ebits, explicit = BINARY[fmt]
    bias = (1 << (ebits - 1)) - 1
    emin, emax = 1 - bias, bias
    return width, precision, ebits, explicit, bias, emin, emax


def bin_decode(fmt, bits):
    """('nan', sign, payload as a fraction of the payload field, payload bits)
    | ('inf', sign) | ('fin', sign, m, e) with value m * 2^e"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    sign = bits >> (width - 1)
    fbits = precision - 1
    if explicit:
        sig = bits & ((1 << precision) - 1)
        biased = (bits >> precision) & ((1 << ebits) - 1)
        if biased == (1 << ebits) - 1:
            if sig & ((1 << fbits) - 1) == 0:
                return ('inf', sign)
            return ('nan', sign, sig & ((1 << (fbits - 1)) - 1), fbits - 1)
        if biased == 0:
            return ('fin', sign, sig, emin - fbits)
        return ('fin', sign, sig, biased - bias - fbits)
    frac = bits & ((1 << fbits) - 1)
    biased = (bits >> fbits) & ((1 << ebits) - 1)
    if biased == (1 << ebits) - 1:
        if frac == 0:
            return ('inf', sign)
        return ('nan', sign, frac & ((1 << (fbits - 1)) - 1), fbits - 1)
    if biased == 0:
        return ('fin', sign, frac, emin - fbits)
    return ('fin', sign, frac | (1 << fbits), biased - bias - fbits)


def bin_encode(fmt, sign, biased, sig):
    """sig: the significand with the integer bit for normal numbers"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    if explicit:
        return (sign << (width - 1)) | (biased << precision) | sig
    return (sign << (width - 1)) | (biased << fbits) | (
        sig & ((1 << fbits) - 1))


def bin_inf(fmt, sign):
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    return bin_encode(fmt, sign, (1 << ebits) - 1,
                      (1 << (precision - 1)) if explicit else 0)


def bin_nan(fmt, sign, payload, quiet=True):
    """payload: the bits below the quiet bit"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    sig = (int(quiet) << (fbits - 1)) | payload
    if explicit:
        sig |= 1 << fbits
    return bin_encode(fmt, sign, (1 << ebits) - 1, sig)


def bin_finite(fmt, sign, m, e):
    """the encoding of the exact value m * 2^e, which must be representable"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    if m == 0:
        return bin_encode(fmt, sign, 0, 0)
    while m < (1 << fbits) and e > emin - fbits:
        m <<= 1
        e -= 1
    while m >= (1 << precision):
        assert m & 1 == 0
        m >>= 1
        e += 1
    if m < (1 << fbits):
        assert e == emin - fbits
        return bin_encode(fmt, sign, 0, m)
    biased = e + fbits + bias
    assert 1 <= biased < (1 << ebits) - 1
    return bin_encode(fmt, sign, biased, m)


# --------------------------------------------------------------------------
# rounding

def round_integer(n, frac, sign, rm, odd):
    """n + frac (0 <= frac < 1) rounded to an integer magnitude, for a number
    of the given sign: returns n or n + 1"""
    if frac == 0:
        return n
    if rm == 1:
        return n + 1 if sign else n
    if rm == 2:
        return n if sign else n + 1
    if rm == 3:
        return n
    half = Fraction(1, 2)
    if frac > half:
        return n + 1
    if frac < half:
        return n
    if rm == 4:
        return n + 1
    return n + 1 if odd(n) else n


def digits(n):
    return len(str(n))


def oracle_b2d(fmt, bits, rm):
    d = bin_decode(fmt, bits)
    if d[0] == 'nan':
        _, sign, payload, pbits = d
        # align the most significant bits
        if pbits >= DEC_PAYLOAD_BITS:
            p = payload >> (pbits - DEC_PAYLOAD_BITS)
        else:
            p = payload << (DEC_PAYLOAD_BITS - pbits)
        if p >= 10 ** (P_DEC - 1):
            p = 0
        return d128_nan(sign, p)
    if d[0] == 'inf':
        return d128_inf(d[1])
    _, sign, m, e = d
    if m == 0:
        return d128_encode(sign, 0, 0)
    # the exact value as c0 * 10^q0 with c0 not divisible by 10
    while m % 2 == 0:
        m //= 2
        e += 1
    if e >= 0:
        c0, q0 = m << e, 0
        while c0 % 10 == 0:
            c0 //= 10
            q0 += 1
    else:
        c0, q0 = m * 5 ** -e, e
    n = digits(c0)
    if n <= P_DEC:
        # exact: the exponent closest to 0
        q = q0 if q0 <= 0 else max(0, q0 - (P_DEC - n))
        return d128_encode(sign, c0 * 10 ** (q0 - q), q)
    big_q = q0 + n - P_DEC
    # c0 * 10^q0 / 10^Q = c0 / 10^(n - 34)
    div = 10 ** (n - P_DEC)
    c, r = divmod(c0, div)
    c = round_integer(c, Fraction(r, div), sign, rm, lambda x: x % 2 == 1)
    if c == 10 ** P_DEC:
        c //= 10
        big_q += 1
    assert Q_MIN <= big_q <= Q_MAX
    return d128_encode(sign, c, big_q)


def oracle_d2b(fmt, bits, rm):
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    d = d128_decode(bits)
    if d[0] == 'nan':
        _, sign, payload = d
        pbits = fbits - 1
        if pbits >= DEC_PAYLOAD_BITS:
            p = payload << (pbits - DEC_PAYLOAD_BITS)
        else:
            p = payload >> (DEC_PAYLOAD_BITS - pbits)
        return bin_nan(fmt, sign, p)
    if d[0] == 'inf':
        return bin_inf(fmt, d[1])
    _, sign, c, q = d
    if c == 0:
        return bin_encode(fmt, sign, 0, 0)
    v = c * Fraction(10) ** q
    # 2^E <= v < 2^(E+1)
    big_e = v.numerator.bit_length() - v.denominator.bit_length()
    if Fraction(2) ** big_e > v:
        big_e -= 1
    assert Fraction(2) ** big_e <= v < Fraction(2) ** (big_e + 1)
    to_inf = rm in (0, 4) or (rm == 2 and not sign) or (rm == 1 and sign)
    if big_e > emax:
        return bin_inf(fmt, sign) if to_inf else bin_finite(
            fmt, sign, (1 << precision) - 1, emax - fbits)
    e_used = max(big_e, emin)
    scaled = v / Fraction(2) ** (e_used - fbits)
    n = scaled.numerator // scaled.denominator
    n = round_integer(n, scaled - n, sign, rm, lambda x: x % 2 == 1)
    if n == 1 << precision:
        n >>= 1
        e_used += 1
    if e_used > emax:
        return bin_inf(fmt, sign) if to_inf else bin_finite(
            fmt, sign, (1 << precision) - 1, emax - fbits)
    return bin_finite(fmt, sign, n, e_used - fbits)


def oracle(op, fmt, rm, bits):
    return oracle_b2d(fmt, bits, rm) if op == 'b2d' else oracle_d2b(
        fmt, bits, rm)


# --------------------------------------------------------------------------
# case generation

# worst cases of scripts/decimal_float_worst_cases.py: (format, m, e) for
# binary to decimal, (format, C', q) for decimal to binary
WORST_B2D = [
    ('binary128', 0x160066871b75060a2cffdd6cf1fd1, -1139),
    ('binary128', 0x1b9b833fe82ae45c899d2ada4a982, 2267),
    ('binary128', 0x1b9b833fe82ae45c899d2ada4a982, 2265),
    ('x87', 0xb35659884ef9c76e, -11088),
    ('x87', 0xef115a7029ea7baa, -12128),
    ('x87', 0xb35659884ef9c76e, -11089),
]
WORST_D2B = [
    ('binary128', 7931154832877072455494309385809871, -3790),
    ('binary128', 8959136708532792770472258677549442, -682),
    ('binary128', 4479568354266396385236129338774721, -682),
    ('x87', 8412339912295694319801911586477137, 702),
    ('x87', 8416038125147809365120364820021026, 4272),
    ('x87', 8214856828731955535658635851450619, -3108),
]


def normalised_binary(fmt, sign, m, e):
    """the encoding of m * 2^e if representable exactly, else None"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    if m == 0:
        return bin_encode(fmt, sign, 0, 0)
    while m >= (1 << precision) and m % 2 == 0:
        m //= 2
        e += 1
    if m >= (1 << precision):
        return None
    while m < (1 << fbits) and e > emin - fbits:
        m <<= 1
        e -= 1
    if m < (1 << fbits):
        if e != emin - fbits:
            # below the subnormal range: representable only if trailing zeros
            while e < emin - fbits and m % 2 == 0:
                m //= 2
                e += 1
            if e != emin - fbits:
                return None
        return bin_encode(fmt, sign, 0, m)
    biased = e + fbits + bias
    if not 1 <= biased < (1 << ebits) - 1:
        return None
    return bin_encode(fmt, sign, biased, m)


def binary_near(fmt, v, rng):
    """a binary number near the positive rational v (the neighbours of the
    nearest one)"""
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    big_e = v.numerator.bit_length() - v.denominator.bit_length()
    if Fraction(2) ** big_e > v:
        big_e -= 1
    big_e = max(min(big_e, emax), emin)
    scaled = v / Fraction(2) ** (big_e - fbits)
    m = round(scaled) + rng.choice([-1, 0, 0, 1])
    m = max(1, min(m, (1 << precision) - 1))
    return normalised_binary(fmt, rng.randrange(2), m, big_e - fbits)


def random_binary(fmt, rng):
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    sign = rng.randrange(2)
    kind = rng.random()
    if kind < 0.45:
        # any finite number, uniform in the exponent
        biased = rng.randrange(1, (1 << ebits) - 1)
        m = rng.randrange(1 << fbits, 1 << precision)
        return bin_encode(fmt, sign, biased, m)
    if kind < 0.55:
        # subnormal
        m = rng.randrange(1, 1 << rng.randint(1, fbits))
        return bin_encode(fmt, sign, 0, m)
    if kind < 0.62:
        # few significant bits (exact decimals and ties are likely)
        m = rng.randrange(1, 1 << rng.randint(1, precision))
        e = rng.randint(-200, 200)
        r = normalised_binary(fmt, sign, m, e)
        if r is not None:
            return r
    if kind < 0.70:
        # near a power of ten
        k = rng.randint(-4960, 4931)
        r = binary_near(fmt, Fraction(10) ** k, rng)
        if r is not None:
            return r
    if kind < 0.78:
        # a decimal tie or exact number of _Decimal128: (2c + 1) / 2 * 10^Q
        big_q = rng.randint(-60, 2)
        c = rng.randrange(10 ** 33, 10 ** 34)
        v = (2 * c + rng.choice([0, 1])) * Fraction(10) ** big_q / 2
        r = normalised_binary(fmt, sign, v.numerator,
                              -(v.denominator.bit_length() - 1)) \
            if v.denominator & (v.denominator - 1) == 0 else None
        if r is not None:
            return r
        # make it representable: odd multiple of a power of two
        n = rng.randint(1, 48)
        j = rng.randrange(2 * 10 ** 33 // 5 ** n, 2 * 10 ** 34 // 5 ** n) | 1
        if j < (1 << precision):
            r = normalised_binary(fmt, sign, j, -(n + 1))
            if r is not None:
                return r
    if kind < 0.84:
        # extremes of the exponent range
        biased = rng.choice([1, 2, 3, (1 << ebits) - 2, (1 << ebits) - 3])
        m = rng.choice([1 << fbits, (1 << precision) - 1,
                        rng.randrange(1 << fbits, 1 << precision)])
        return bin_encode(fmt, sign, biased, m)
    if kind < 0.90:
        # NaNs: quiet or signalling, with random payloads
        payload = rng.choice([0, 1, rng.randrange(1 << (fbits - 1)),
                              (1 << (fbits - 1)) - 1])
        quiet = rng.randrange(2)
        if not quiet and payload == 0:
            payload = 1
        return bin_nan(fmt, sign, payload, quiet)
    if kind < 0.93:
        return rng.choice([bin_inf(fmt, sign), bin_encode(fmt, sign, 0, 0)])
    # integers and powers of ten that are exact
    k = rng.randint(0, 48)
    return normalised_binary(fmt, sign, rng.randint(1, 1000) * 10 ** k, 0) \
        or bin_encode(fmt, sign, 0, 0)


def random_decimal(fmt, rng):
    width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
    fbits = precision - 1
    sign = rng.randrange(2)
    kind = rng.random()
    if kind < 0.35:
        # in the range of the binary format
        q = rng.randint(-5000, 4935)
        c = rng.randrange(1, 10 ** P_DEC) if rng.random() < 0.3 else \
            rng.randrange(10 ** 33, 10 ** 34)
        return d128_encode(sign, c, q)
    if kind < 0.45:
        # anywhere in the decimal range
        return d128_encode(sign, rng.randrange(10 ** P_DEC),
                           rng.randint(Q_MIN, Q_MAX))
    if kind < 0.53:
        # binary subnormal range and the boundaries of underflow
        v = Fraction(2) ** rng.randint(emin - fbits - 3, emin + 2) * \
            Fraction(rng.randrange(1, 1 << 20), 1 << 19)
        return decimal_near(sign, v, rng)
    if kind < 0.60:
        # near the overflow threshold and the largest finite number
        top = Fraction(2) ** (emax + 1)
        v = rng.choice([top, top * (1 - Fraction(1, 2 ** precision)),
                        top * (1 - Fraction(1, 2 ** (precision + 1))),
                        top * (1 - Fraction(1, 2 ** (precision - 1)))])
        return decimal_near(sign, v, rng)
    if kind < 0.67:
        # exact binary numbers and midpoints of binary numbers
        for _ in range(100):
            if rng.randrange(2):
                # w * 2^-n = (w * 5^n) * 10^-n
                n = rng.randint(0, 48)
                c = rng.randrange(1, 1 << precision) * 5 ** n
                if c < 10 ** P_DEC:
                    return d128_encode(sign, c, -n)
                continue
            # j * 2^k with j odd, 2^P < j < 2^(P+1), and j = u * 5^qq
            qq = rng.randint(0, 6)
            lo = -(-(1 << precision) // 5 ** qq)
            hi = (1 << (precision + 1)) // 5 ** qq
            if lo >= hi:
                continue
            u = rng.randrange(lo, hi) | 1
            j = u * 5 ** qq
            if not (1 << precision) < j < (1 << (precision + 1)):
                continue
            k = rng.randint(-20, 10)
            if k >= qq:
                c, q = u << (k - qq), qq
            elif qq == 0:
                c, q = j * 5 ** -k, k
            else:
                continue
            if c < 10 ** P_DEC:
                return d128_encode(sign, c, q)
        return d128_encode(sign, 5, -1)
    if kind < 0.74:
        # NaNs: quiet or signalling, canonical or not
        payload = rng.choice([0, 1, rng.randrange(10 ** 33),
                              10 ** 33 - 1, 10 ** 33,
                              rng.randrange(1 << DEC_PAYLOAD_BITS)])
        return d128_nan(sign, payload, rng.randrange(2))
    if kind < 0.78:
        return d128_inf(sign)
    if kind < 0.83:
        # zeros and non-canonical coefficients
        q = rng.randint(Q_MIN, Q_MAX)
        b = rng.random()
        if b < 0.5:
            return d128_encode(sign, 0, q)
        if b < 0.75:
            return (sign << 127) | ((q + BIAS_DEC) << 113) | rng.randrange(
                10 ** P_DEC, 1 << 113)
        return (sign << 127) | (3 << 125) | ((q + BIAS_DEC) << 111) | \
            rng.randrange(1 << 111)
    if kind < 0.90:
        # few digits
        c = rng.randrange(1, 10 ** rng.randint(1, 10))
        q = rng.randint(-80, 80)
        return d128_encode(sign, c, q)
    # near a binary midpoint
    big_e = rng.randint(emin - fbits, emax)
    m = rng.randrange(1 << fbits, 1 << precision)
    v = Fraction(2 * m + 1) * Fraction(2) ** (big_e - fbits - 1)
    return decimal_near(sign, v, rng)


def exact_decimal(sign, v):
    """v as a _Decimal128 number if exactly representable"""
    q = 0
    while v.denominator != 1:
        v *= 10
        q -= 1
        if q < -6200:
            return None
    n = v.numerator
    while n % 10 == 0 and n >= 10 ** P_DEC:
        n //= 10
        q += 1
    if n >= 10 ** P_DEC or not Q_MIN <= q <= Q_MAX:
        return None
    return d128_encode(sign, n, q)


def decimal_near(sign, v, rng):
    """a 34-digit decimal number next to the positive rational v"""
    n = 0
    big_q = 0
    # 10^33 <= v / 10^Q < 10^34
    s = v.numerator.bit_length() - v.denominator.bit_length()
    big_q = int(s * 0.30103) - 33
    while v / Fraction(10) ** big_q >= 10 ** 34:
        big_q += 1
    while v / Fraction(10) ** big_q < 10 ** 33:
        big_q -= 1
    scaled = v / Fraction(10) ** big_q
    n = scaled.numerator // scaled.denominator + rng.choice([-1, 0, 0, 1, 1])
    n = max(1, min(n, 10 ** P_DEC - 1))
    big_q = max(Q_MIN, min(big_q, Q_MAX))
    return d128_encode(sign, n, big_q)


def generate(args):
    rng = random.Random(args.seed)
    cases = []
    specials = {}
    formats = args.formats.split(',')
    for fmt in formats:
        width, precision, ebits, explicit, bias, emin, emax = bin_params(fmt)
        fbits = precision - 1
        special = [
            bin_encode(fmt, 0, 0, 0), bin_encode(fmt, 1, 0, 0),
            bin_inf(fmt, 0), bin_inf(fmt, 1),
            bin_nan(fmt, 0, 0), bin_nan(fmt, 1, 0), bin_nan(fmt, 0, 1, False),
            bin_nan(fmt, 0, (1 << (fbits - 1)) - 1),
            bin_nan(fmt, 1, (1 << (fbits - 1)) - 1, False),
            bin_encode(fmt, 0, 0, 1), bin_encode(fmt, 1, 0, 1),
            bin_encode(fmt, 0, 0, (1 << fbits) - 1),
            bin_encode(fmt, 0, 1, 1 << fbits),
            bin_encode(fmt, 0, (1 << ebits) - 2, (1 << precision) - 1),
            bin_encode(fmt, 1, (1 << ebits) - 2, (1 << precision) - 1),
            normalised_binary(fmt, 0, 1, 0), normalised_binary(fmt, 0, 1, -1),
            normalised_binary(fmt, 0, 10 ** 33, 0),
            normalised_binary(fmt, 0, 10 ** 34 - 2, 0) or
            normalised_binary(fmt, 0, 10 ** 19, 0),
            normalised_binary(fmt, 0, 5 ** 40, 40),
            normalised_binary(fmt, 1, 5 ** 27, 27),
            normalised_binary(fmt, 0, 1, -48),
            normalised_binary(fmt, 0, 3, -48),
            normalised_binary(fmt, 0, 1, -49),
            normalised_binary(fmt, 0, (1 << precision) - 1, 0),
            normalised_binary(fmt, 0, 2 ** 112 + 1, -1) or
            normalised_binary(fmt, 0, 2 ** 63 + 1, -1),
        ]
        if explicit:
            # pseudo-denormal, pseudo-infinity, pseudo-NaN
            special += [bin_encode(fmt, 0, 0, (1 << fbits) | 5),
                        bin_encode(fmt, 0, (1 << ebits) - 1, 0),
                        bin_encode(fmt, 1, (1 << ebits) - 1, 7)]
        for fm, m, e in WORST_B2D:
            if fm != fmt:
                continue
            for dm in (-1, 0, 1):
                special.append(normalised_binary(fmt, 0, m + dm, e))
        for bits in special:
            if bits is None:
                continue
            for rm in range(5):
                cases.append(('b2d', fmt, rm, bits))
        dspecial = [
            d128_encode(0, 0, 0), d128_encode(1, 0, Q_MAX),
            d128_encode(0, 0, Q_MIN), d128_inf(0), d128_inf(1),
            d128_nan(0, 0), d128_nan(1, 12345, True), d128_nan(0, 10 ** 33 - 1),
            d128_nan(0, 10 ** 33), d128_encode(0, 1, Q_MIN),
            d128_encode(0, 10 ** 34 - 1, Q_MAX), d128_encode(1, 1, 0),
            d128_encode(0, 5, -1), d128_encode(0, 5 ** 48, -48),
            d128_encode(0, 1, 40), d128_encode(0, 10 ** 33, 7),
            d128_encode(0, 1, 4932), d128_encode(0, 1, 4933),
            d128_encode(0, 10 ** 34 - 1, -5000), d128_encode(0, 1, -4966),
            d128_encode(0, 1, -4950), d128_encode(0, 1, -4951),
            d128_encode(0, 10 ** 34 - 1, -4999),
            (3 << 125) | (BIAS_DEC << 111) | 1,
        ]
        for fm, c, q in WORST_D2B:
            if fm != fmt:
                continue
            for dc in (-1, 0, 1):
                # C' is normalised to 113 bits: the coefficient is C' / 2^z
                cc = c + dc
                while cc >= 10 ** P_DEC:
                    cc //= 2
                dspecial.append(d128_encode(0, cc, q))
        for bits in dspecial:
            for rm in range(5):
                cases.append(('d2b', fmt, rm, bits))
        specials[fmt] = (sum(1 for c in cases if c[:2] == ('b2d', fmt)),
                         sum(1 for c in cases if c[:2] == ('d2b', fmt)))
        for _ in range(args.count):
            cases.append(('b2d', fmt, rng.randrange(5),
                          random_binary(fmt, rng)))
            cases.append(('d2b', fmt, rng.randrange(5),
                          random_decimal(fmt, rng)))
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'cases.txt'), 'w') as f, \
            open(os.path.join(args.out, 'oracle.txt'), 'w') as g:
        for op, fmt, rm, bits in cases:
            f.write('%s %s %d %x\n' % (op, fmt, rm, bits))
            g.write('%x\n' % oracle(op, fmt, rm, bits))
    with open(os.path.join(args.out, 'generate.txt'), 'w') as f:
        f.write('generate --seed %d --count %d --formats %s\n' %
                (args.seed, args.count, args.formats))
    with open(os.path.join(args.out, 'specials.txt'), 'w') as f:
        for fmt, (b2d, d2b) in specials.items():
            f.write('b2d %s %d\nd2b %s %d\n' % (fmt, b2d, fmt, d2b))
    print('%d cases' % len(cases))


def read_cases(out):
    with open(os.path.join(out, 'cases.txt')) as f:
        cases = [(op, fmt, int(rm), int(bits, 16)) for op, fmt, rm, bits in
                 (line.split() for line in f)]
    with open(os.path.join(out, 'oracle.txt')) as f:
        results = [int(line, 16) for line in f]
    return cases, results


# --------------------------------------------------------------------------
# native results (libgcc)

NATIVE_HEADER = r'''
#include <stdio.h>
#include <string.h>
typedef unsigned __int128 U128;
void __dfp_set_round(int);
static void print128(U128 v)
{
  printf("%llx%016llx\n", (unsigned long long)(v >> 64),
         (unsigned long long)v);
}
'''


def native(args):
    cases, results = read_cases(args.out)
    formats = args.formats.split(',')
    path = os.path.join(args.out, 'native.c')
    selected = [(i, c) for i, c in enumerate(cases) if c[1] in formats]
    with open(path, 'w') as f:
        f.write(NATIVE_HEADER)
        f.write('static const struct { int op, fmt, rm; U128 in; } C[] = {\n')
        for _, (op, fmt, rm, bits) in selected:
            f.write('  {%d, %d, %d, (U128)0x%xULL << 64 | 0x%xULL},\n' % (
                op == 'd2b', fmt == 'x87', rm, bits >> 64,
                bits & ((1 << 64) - 1)))
        f.write('};\n')
        f.write(r'''
int main(void)
{
  for(unsigned i = 0; i < sizeof(C) / sizeof(C[0]); ++i)
  {
    volatile U128 in = C[i].in;
    U128 out = 0, x = in;
    __dfp_set_round(C[i].rm);
    if(C[i].op == 0)
    {
      _Decimal128 d;
      if(C[i].fmt == 0)
      {
        _Float128 b;
        memcpy(&b, &x, 16);
        d = b;
      }
      else
      {
#ifdef __x86_64__
        long double b;
        memset(&b, 0, sizeof b);
        memcpy(&b, &x, 10);
        d = b;
#else
        d = 0;
#endif
      }
      memcpy(&out, &d, 16);
    }
    else
    {
      _Decimal128 d;
      memcpy(&d, &x, 16);
      if(C[i].fmt == 0)
      {
        _Float128 b = d;
        memcpy(&out, &b, 16);
      }
      else
      {
#ifdef __x86_64__
        long double b = d;
        memcpy(&out, &b, 10);
#endif
      }
    }
    __dfp_set_round(0);
    print128(out);
  }
  return 0;
}
''')
    exe = os.path.join(args.out, 'native')
    subprocess.check_call(args.cc.split() + ['-O1', '-o', exe, path])
    run = (args.run.split() if args.run else []) + [exe]
    out = subprocess.check_output(run, text=True).split()
    assert len(out) == len(selected)
    native_results = {}
    for (i, _), r in zip(selected, out):
        native_results[i] = int(r, 16)
    with open(os.path.join(args.out, 'native-%s.txt' % '-'.join(formats)),
              'w') as f:
        for i, _ in selected:
            f.write('%x\n' % native_results[i])
    mismatches = 0
    counts = {}
    for i, (op, fmt, rm, bits) in selected:
        key = (op, fmt)
        counts[key] = counts.get(key, 0) + 1
        if native_results[i] != results[i]:
            mismatches += 1
            print('MISMATCH %s %s rm=%d in=%x libgcc=%x oracle=%x%s' % (
                op, fmt, rm, bits, native_results[i], results[i],
                describe(op, fmt, bits, native_results[i], results[i])))
    for key, n in sorted(counts.items()):
        print('%s %s: %d cases' % (key[0], key[1], n))
    print('%d mismatches' % mismatches)


def describe(op, fmt, bits, got, want):
    """a human-readable description of a case"""
    def dec(b):
        d = d128_decode(b)
        if d[0] == 'fin':
            return '%s%dE%d' % ('-' if d[1] else '', d[2], d[3])
        return str(d)

    def binary(b):
        d = bin_decode(fmt, b)
        if d[0] == 'fin':
            return '%s%#x*2^%d' % ('-' if d[1] else '', d[2], d[3])
        return str(d)
    if op == 'b2d':
        return ' (%s -> libgcc %s, exact %s)' % (binary(bits), dec(got),
                                                  dec(want))
    return ' (%s -> libgcc %s, exact %s)' % (dec(bits), binary(got),
                                              binary(want))


# --------------------------------------------------------------------------
# CBMC

CBMC_HEADER = r'''#include <assert.h>
typedef unsigned __int128 U128;
void __dfp_set_round(int);
unsigned nondet_unsigned(void);
#define D128(v) (((union { U128 u; _Decimal128 d; }){.u = (v)}).d)
#define BD128(x) (((union { _Decimal128 d; U128 u; }){.d = (x)}).u)
#define F128(v) (((union { U128 u; _Float128 f; }){.u = (v)}).f)
#define BF128(x) (((union { _Float128 f; U128 u; }){.f = (x)}).u)
'''


def c_literal(v):
    return '((U128)0x%xULL << 64 | 0x%xULL)' % (v >> 64, v & ((1 << 64) - 1))


def cbmc_program(op, entries):
    """a program that checks the entries (rm, input, result) of one
    operation, the input chosen by a nondeterministic index"""
    lines = [CBMC_HEADER]
    lines.append('static const U128 A[] = {%s};' % ', '.join(
        c_literal(e[1]) for e in entries))
    lines.append('static const U128 R[] = {%s};' % ', '.join(
        c_literal(e[2]) for e in entries))
    lines.append('static const int M[] = {%s};' % ', '.join(
        str(e[0]) for e in entries))
    lines.append('int main(void)\n{')
    lines.append('  unsigned i = nondet_unsigned();')
    lines.append('  __CPROVER_assume(i < %d);' % len(entries))
    lines.append('  __dfp_set_round(M[i]);')
    if op == 'b2d':
        lines.append('  assert(BD128((_Decimal128)F128(A[i])) == R[i]);')
    else:
        lines.append('  assert(BF128((_Float128)D128(A[i])) == R[i]);')
    lines.append('  return 0;\n}')
    return '\n'.join(lines) + '\n'


def run_cbmc(job):
    cbmc, path, timeout = job
    try:
        p = subprocess.run(
            ['bash', '-c', 'ulimit -v 33554432; exec "$@"', 'cbmc', cbmc,
             '--arch', 'arm64', path], capture_output=True, text=True,
            timeout=timeout)
        out = p.stdout + p.stderr
    except subprocess.TimeoutExpired:
        return path, 'TIMEOUT', ''
    m = re.search(r'Runtime decision procedure: ([0-9.]+)s', out)
    status = 'SUCCESS' if 'VERIFICATION SUCCESSFUL' in out else 'FAILURE'
    return path, status, (m.group(1) if m else '?') + '\n' + (
        out if status != 'SUCCESS' else '')


def cbmc(args):
    cases, results = read_cases(args.out)
    formats = args.formats.split(',')
    groups = {}
    for (op, fmt, rm, bits), r in zip(cases, results):
        if fmt not in formats:
            continue
        groups.setdefault(op, []).append((rm, bits, r))
    jobs = []
    for op, entries in groups.items():
        for n in range(0, len(entries), args.per_file):
            path = os.path.join(args.out, 'cbmc_%s_%04d.c' % (op, n))
            with open(path, 'w') as f:
                f.write(cbmc_program(op, entries[n:n + args.per_file]))
            jobs.append((args.cbmc, path, args.timeout))
    failures = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for path, status, info in pool.map(run_cbmc, jobs):
            print('%s %s %s' % (os.path.basename(path), status,
                                info.splitlines()[0]))
            if status != 'SUCCESS':
                failures += 1
                print(info)
            sys.stdout.flush()
    print('%d files, %d failures' % (len(jobs), failures))


# --------------------------------------------------------------------------
# regression test

def regression(args):
    """a regression test with the special cases and a sample of the random
    ones, in groups of args.group_size cases whose input a nondeterministic
    index selects"""
    cases, results = read_cases(args.out)
    specials = {}
    with open(os.path.join(args.out, 'specials.txt')) as f:
        for line in f:
            op, fmt, n = line.split()
            specials[(op, fmt)] = int(n)
    rng = random.Random(0)
    groups = []
    total = 0
    for op in ('b2d', 'd2b'):
        group = [(rm, bits, r) for (o, fmt, rm, bits), r in zip(cases, results)
                 if o == op and fmt == 'binary128']
        n = specials[(op, 'binary128')]
        selected = group[:n:args.specials_stride] + rng.sample(
            group[n:], min(args.random, len(group) - n))
        total += len(selected)
        for i in range(0, len(selected), args.group_size):
            groups.append((op, selected[i:i + args.group_size]))
    os.makedirs(args.dest, exist_ok=True)
    with open(os.path.join(args.out, 'generate.txt')) as g:
        generate_args = g.read().strip()
    with open(os.path.join(args.dest, 'main.c'), 'w') as f:
        f.write('// clang-format off\n')
        f.write('// decimal_float_wide_differential.py %s\n' % generate_args)
        f.write('// decimal_float_wide_differential.py regression '
                '--random %d --group-size %d --specials-stride %d\n' % (
                    args.random, args.group_size, args.specials_stride))
        f.write('// The expected results are those of the exact oracle of the '
                'script.\n')
        f.write(CBMC_HEADER)
        for n, (op, entries) in enumerate(groups):
            f.write('static const U128 A%d[] = {\n%s};\n' % (n, ''.join(
                '  %s,\n' % c_literal(e[1]) for e in entries)))
            f.write('static const U128 R%d[] = {\n%s};\n' % (n, ''.join(
                '  %s,\n' % c_literal(e[2]) for e in entries)))
            f.write('static const int M%d[] = {%s};\n' % (n, ', '.join(
                str(e[0]) for e in entries)))
        f.write('int main(void)\n{\n')
        f.write('#if defined(__GNUC__) && !defined(__clang__)\n')
        for n, (op, entries) in enumerate(groups):
            f.write('  {\n    unsigned i = nondet_unsigned();\n')
            f.write('    __CPROVER_assume(i < %d);\n' % len(entries))
            f.write('    __dfp_set_round(M%d[i]);\n' % n)
            if op == 'b2d':
                f.write('    assert(BD128((_Decimal128)F128(A%d[i])) == '
                        'R%d[i]);\n' % (n, n))
            else:
                f.write('    assert(BF128((_Float128)D128(A%d[i])) == '
                        'R%d[i]);\n' % (n, n))
            f.write('  }\n')
        f.write('#endif\n  return 0;\n}\n// clang-format on\n')
    print('%d cases in %d groups' % (total, len(groups)))


# --------------------------------------------------------------------------
# unit test

def unit(args):
    """replace the cases between the markers in the unit test args.test with
    the first args.specials and a sample of args.random further cases of each
    operation and format"""
    cases, results = read_cases(args.out)
    formats = args.formats.split(',')
    with open(os.path.join(args.out, 'generate.txt')) as g:
        generate_args = g.read().strip()
    specials = {}
    with open(os.path.join(args.out, 'specials.txt')) as f:
        for line in f:
            op, fmt, n = line.split()
            specials[(op, fmt)] = int(n)
    selected = []
    rng = random.Random(0)
    for fmt, random_count in zip(formats, args.random):
        for op in ('b2d', 'd2b'):
            group = [(c, r) for c, r in zip(cases, results)
                     if c[0] == op and c[1] == fmt]
            n = specials[(op, fmt)] if args.specials else 0
            rest = group[n:]
            selected += group[:n] + rng.sample(rest, min(random_count,
                                                         len(rest)))
    lines = ['// clang-format off',
             '// generated by scripts/decimal_float_wide_differential.py:',
             '//   %s' % generate_args,
             '//   unit --formats %s --random %s%s' % (
                 args.formats, ','.join(map(str, args.random)),
                 '' if args.specials else ' --no-specials')]
    for (op, fmt, rm, bits), r in selected:
        lines.append('{"%s", "%s", %d, "%x", "%x"},' % (op, fmt, rm, bits, r))
    lines.append('// clang-format on')
    with open(args.test) as f:
        text = f.read()
    begin = text.index('// BEGIN GENERATED CASES\n') + len(
        '// BEGIN GENERATED CASES\n')
    end = text.index('// END GENERATED CASES')
    with open(args.test, 'w') as f:
        f.write(text[:begin] + '\n'.join(lines) + '\n' + text[end:])
    print('%d cases' % len(selected))


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    g = sub.add_parser('generate')
    g.add_argument('--seed', type=int, default=1)
    g.add_argument('--count', type=int, default=200)
    g.add_argument('--out', required=True)
    g.add_argument('--formats', default='binary128,x87')
    n = sub.add_parser('native')
    n.add_argument('--out', required=True)
    n.add_argument('--cc', default='gcc')
    n.add_argument('--run', default='')
    n.add_argument('--formats', default='binary128')
    c = sub.add_parser('cbmc')
    c.add_argument('--out', required=True)
    c.add_argument('--cbmc', required=True)
    c.add_argument('--jobs', type=int, default=8)
    c.add_argument('--per-file', type=int, default=20)
    c.add_argument('--timeout', type=int, default=1800)
    c.add_argument('--formats', default='binary128')
    r = sub.add_parser('regression')
    r.add_argument('--out', required=True)
    r.add_argument('--dest', required=True)
    r.add_argument('--random', type=int, default=60)
    r.add_argument('--group-size', type=int, default=50)
    r.add_argument('--specials-stride', type=int, default=1)
    u = sub.add_parser('unit')
    u.add_argument('--out', required=True)
    u.add_argument('--test', required=True)
    u.add_argument('--formats', default='x87,binary128')
    u.add_argument('--no-specials', dest='specials', action='store_false')
    u.add_argument('--random', default=[50, 20],
                   type=lambda v: [int(x) for x in v.split(',')])
    args = parser.parse_args()
    {'generate': generate, 'native': native, 'cbmc': cbmc,
     'regression': regression, 'unit': unit}[args.command](args)


if __name__ == '__main__':
    main()
