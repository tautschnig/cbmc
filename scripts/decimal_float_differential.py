#!/usr/bin/env python3
"""Differential testing of CBMC's decimal floating-point arithmetic.

Generates random and edge-case operands of _Decimal32, _Decimal64 and
_Decimal128 (BID encoding), computes the results of GCC's implementation
(libgcc) by compiling and running a native program, checks them against exact
results (an oracle in Python, see "Exact results" below), and checks that CBMC
computes the exact results, bit for bit:

  decimal_float_differential.py generate --seed 1 --count 200 --out DIR
      writes DIR/cases.txt, with, after the random and edge cases, cases of
      the known libgcc bugs (see below)
  decimal_float_differential.py generate-wide --seed 1 --count 200 --out DIR
      [--binary f128,f80] [--widths 32,64]
      writes DIR/cases.txt with the conversions between _Decimal32/_Decimal64
      and _Float128 (f128) or the x87 extended format (f80, long double on
      x86): edge cases in all five rounding modes (zeros, subnormal numbers of
      both formats, the largest and smallest numbers, numbers around the
      thresholds of overflow and underflow and around those beyond which
      CBMC's circuits clamp the exponent, decimal and binary ties and the
      numbers around them, exact results, NaNs with payloads, infinities,
      the x87 encodings with a clear integer bit) and COUNT random ones
  decimal_float_differential.py native --out DIR [--cc gcc] [--run CMD]
      compiles DIR/native.c with CC and runs it on DIR/cases.txt, which gives
      DIR/expected.txt; CMD, if given, is a prefix for running the binary
      (e.g., a container invocation, or qemu-x86_64 for a binary of
      x86_64-linux-gnu-gcc -static); cases of the x87 format give "x" on other
      targets
  decimal_float_differential.py oracle --out DIR [--expected FILE]
      compares libgcc's results of all cases with the exact ones, and lists
      the cases where they differ, by known libgcc bug (LIBGCC) or as
      differences without a known cause (DIFF, exit status 1)
  decimal_float_differential.py regression --out DIR --dest TESTDIR
      [--ops add,sub] [--max-per-group N] [--sample --seed S] [--libgcc-bugs]
      writes a regression test (TESTDIR/main.c, TESTDIR/test.desc) with at
      most N cases of each operation, format and type (the first ones, or,
      with --sample, a random choice), with the exact results; it leaves out
      the cases where libgcc's result is not the exact one (so that a native
      build of the test passes), unless --libgcc-bugs is given
  decimal_float_differential.py unit-table --out DIR [options of regression]
      prints such cases as C++ tables for unit tests
  decimal_float_differential.py cbmc --out DIR --cbmc PATH [--symbolic]
      [--chunk N] [--jobs J] [--preprocessed] [--cbmc-options OPTIONS]
      writes one C file per operation and format, with the operands and the
      exact results (including the cases where libgcc's result differs), and
      runs CBMC on each; with --symbolic, the operands
      are chosen by a nondeterministic index, so that the solver, rather
      than constant propagation, computes the results (conversions of binary
      types wider than --max-symbolic-binary bits are left out); with
      --preprocessed, the files are .i files without system headers, so that
      e.g. --cbmc-options "--arch x86_64" works on other hosts

Operations: add sub mul div (results compared bit for bit), eq ne lt le gt
ge (0 or 1), conv (between decimal formats), toint (to integer types, as
GCC converts them), fromint (from integer types), fromflt and toflt (from and
to _Float16, float, double and _Float128, and, with generate-wide, the x87
format). Each case uses one of the five decimal rounding modes of libgcc
(__dfp_set_round).

Exact results: Python's decimal module (IEEE 754-2008 decimal arithmetic) for
the operations on and the conversions between decimal numbers and from
integers, and rational arithmetic for the conversions between binary and
decimal numbers, with libgcc's conventions where IEEE 754 and C leave a choice
(see exact_result). Conversions of out-of-range values to integer types are
undefined in C; the cases include them, and their exact results are libgcc's.
Every difference between libgcc's result and the exact one is either a known
libgcc bug (LIBGCC_BUGS: GCC PR 128624, conversions of 2^31 and 2^63 to 32- and
64-bit unsigned types; PR 128634, double rounding of 64-bit integers converted
to _Decimal32; (_Decimal32)INT_MIN and (_Decimal64)INT_MIN of an int, not yet
reported; and, not yet reported, binary to _Decimal128 of exact integers above
10^34 with truncating rounding, and _Decimal128 to binary128 with subnormal
results in [2^-16446, 2^-16445) rounded to nearest) or a difference without a
known cause, which the oracle command reports and the cbmc, regression and
unit-table commands refuse. libgcc's conversions of x87 unnormals and pseudo-
zeros (a clear integer bit with an exponent that is neither zero nor all ones)
assume a set integer bit and do not give their values; CBMC, and the oracle,
use their values. libgcc converts decimal numbers to _Float16 via float; CBMC
does so, too, but does not model the payloads of NaNs that the conversion from
float to _Float16 gives, so such cases are excluded.
"""

import argparse
import concurrent.futures
import decimal
import math
import os
import random
import subprocess
import sys
import textwrap

FORMATS = {
    32: dict(p=7, emax=96, ebits=8),
    64: dict(p=16, emax=384, ebits=10),
    128: dict(p=34, emax=6144, ebits=14),
}
for _w, _f in FORMATS.items():
    _f['bias'] = _f['emax'] + _f['p'] - 2
    _f['qmin'] = -_f['bias']
    _f['qmax'] = _f['emax'] - _f['p'] + 1
    _f['cb'] = _w - 1 - _f['ebits']
    _f['payload_bits'] = _w - _f['ebits'] - 4

BINARY = {
    # name: (width, exponent bits, fraction bits, C type, union member type)
    'f16': (16, 5, 10, '_Float16', 'unsigned short'),
    'f32': (32, 8, 23, 'float', 'unsigned'),
    'f64': (64, 11, 52, 'double', 'unsigned long long'),
    'f128': (128, 15, 112, '_Float128', 'U128'),
}

# The x87 extended format (long double on x86), stored in 16 bytes on x86_64:
# the trailing significand (bits 0 to 62), the explicit integer bit (63), the
# biased exponent (64 to 78) and the sign (79). Its conversions are generated
# by generate-wide only, and computed natively only by an x86 binary.
X87 = 'f80'
WIDE_BINARY = {
    X87: (128, 15, 63, 'long double', 'U128'),
}


def binary_format(name):
    """(storage width, exponent bits, fraction bits, C type, union type)"""
    return BINARY[name] if name in BINARY else WIDE_BINARY[name]

ARITH = ['add', 'sub', 'mul', 'div']
REL = ['eq', 'ne', 'lt', 'le', 'gt', 'ge']
INT_TYPES = {
    # name: (width, signed, C type)
    'i8': (8, True, 'signed char'),
    'u8': (8, False, 'unsigned char'),
    'i16': (16, True, 'short'),
    'u16': (16, False, 'unsigned short'),
    'i32': (32, True, 'int'),
    'u32': (32, False, 'unsigned int'),
    'i64': (64, True, 'long long'),
    'u64': (64, False, 'unsigned long long'),
    'i128': (128, True, '__int128'),
    'u128': (128, False, 'unsigned __int128'),
    'bool': (8, False, '_Bool'),
}


def encode(width, sign, coefficient, exponent):
    f = FORMATS[width]
    biased = exponent + f['bias']
    assert 0 <= biased < (1 << f['ebits'])
    cb = f['cb']
    if coefficient < (1 << cb):
        bits = (biased << cb) | coefficient
    else:
        assert coefficient < (1 << cb) + (1 << (cb - 2))
        bits = (3 << (width - 3)) | (biased << (cb - 2)) | (
            coefficient - (1 << cb))
    return bits | (sign << (width - 1))


def infinity(width, sign):
    return (sign << (width - 1)) | (0x1e << (width - 6))


def nan(width, sign, signalling, payload):
    return ((sign << (width - 1)) | (0x1f << (width - 6))
            | (signalling << (width - 7)) | payload)


def random_coefficient(rng, p):
    kind = rng.random()
    if kind < 0.1:
        return 10 ** p - 1
    if kind < 0.2:
        return 10 ** rng.randrange(p)
    if kind < 0.3:
        return 5 * 10 ** rng.randrange(p)
    if kind < 0.4:
        # trailing zeros
        digits = rng.randint(1, p)
        c = rng.randrange(10 ** (digits - 1), 10 ** digits)
        z = rng.randint(0, p - digits)
        return c * 10 ** z
    digits = rng.randint(1, p)
    return rng.randrange(10 ** (digits - 1), 10 ** digits)


def random_exponent(rng, f):
    kind = rng.random()
    if kind < 0.4:
        return rng.randint(-2 * f['p'], 2 * f['p'])
    if kind < 0.55:
        return rng.randint(f['qmin'], f['qmin'] + 2 * f['p'])
    if kind < 0.7:
        return rng.randint(f['qmax'] - 2 * f['p'], f['qmax'])
    return rng.randint(f['qmin'], f['qmax'])


def random_value(rng, width, special=0.1):
    f = FORMATS[width]
    sign = rng.randrange(2)
    r = rng.random()
    if r < special:
        kind = rng.randrange(6)
        if kind == 0:
            return infinity(width, sign)
        if kind == 1:
            payload = rng.choice(
                [0, 1, rng.randrange(10 ** (f['p'] - 1)),
                 rng.randrange(1 << f['payload_bits'])])
            return nan(width, sign, rng.randrange(2), payload)
        if kind == 2:
            return encode(width, sign, 0, random_exponent(rng, f))
        if kind == 3:
            # non-canonical coefficient
            cb = f['cb']
            if width == 128:
                low = 10 ** f['p']
                c = rng.randrange(low, 1 << cb)
                return encode(width, sign, c, random_exponent(rng, f))
            c = rng.randrange(10 ** f['p'], (1 << cb) + (1 << (cb - 2)))
            return encode(width, sign, c, random_exponent(rng, f))
        if kind == 4:
            # non-canonical infinity
            return infinity(width, sign) | rng.randrange(1 << (width - 8))
        return encode(width, sign, rng.randrange(1, 10 ** f['p']), f['qmin'])
    return encode(width, sign, random_coefficient(rng, f['p']),
                  random_exponent(rng, f))


def decode(width, bits):
    """(sign, coefficient, exponent) of a finite number, or None."""
    f = FORMATS[width]
    sign = bits >> (width - 1)
    if (bits >> (width - 6)) & 0x1e == 0x1e:
        return None
    cb = f['cb']
    if (bits >> (width - 3)) & 3 == 3:
        biased = (bits >> (cb - 2)) & ((1 << f['ebits']) - 1)
        c = (1 << cb) + (bits & ((1 << (cb - 2)) - 1))
    else:
        biased = (bits >> cb) & ((1 << f['ebits']) - 1)
        c = bits & ((1 << cb) - 1)
    if c >= 10 ** f['p']:
        c = 0
    return sign, c, biased - f['bias']


def related_value(rng, width, a):
    """A value that is close to a, or shares its exponent, or cancels it."""
    f = FORMATS[width]
    d = decode(width, a)
    if d is None or rng.random() < 0.3:
        return random_value(rng, width)
    sign, c, q = d
    kind = rng.randrange(5)
    if kind == 0:
        # cohort member or the same value
        shift = rng.randint(-3, 3)
        if shift > 0 and c * 10 ** shift < 10 ** f['p'] and \
                q - shift >= f['qmin']:
            return encode(width, sign, c * 10 ** shift, q - shift)
        return encode(width, sign ^ rng.randrange(2), c, q)
    if kind == 1:
        # nearly cancels
        c2 = max(0, min(10 ** f['p'] - 1, c + rng.randint(-3, 3)))
        return encode(width, sign ^ 1, c2, q)
    if kind == 2:
        # nearby exponent
        q2 = max(f['qmin'], min(f['qmax'], q + rng.randint(-f['p'] - 3,
                                                           f['p'] + 3)))
        return encode(width, rng.randrange(2),
                      random_coefficient(rng, f['p']), q2)
    if kind == 3:
        # exponent far away
        q2 = max(f['qmin'], min(f['qmax'], q + rng.choice([-1, 1]) *
                                rng.randint(f['p'], 3 * f['p'])))
        return encode(width, rng.randrange(2),
                      random_coefficient(rng, f['p']), q2)
    return random_value(rng, width)


def random_binary(rng, name):
    width, ebits, fbits, _, _ = BINARY[name]
    sign = rng.randrange(2)
    bias = (1 << (ebits - 1)) - 1
    kind = rng.random()
    if kind < 0.05:
        e, f = 0, 0
    elif kind < 0.1:
        e, f = (1 << ebits) - 1, 0
    elif kind < 0.15:
        e, f = (1 << ebits) - 1, rng.randrange(1, 1 << fbits)
    elif kind < 0.2:
        e, f = 0, rng.randrange(1, 1 << fbits)
    elif kind < 0.45:
        # an integer or a short binary fraction
        e = bias + rng.randrange(min(fbits + 8, bias))
        f = rng.randrange(1 << fbits) >> rng.randrange(fbits + 1)
        f <<= fbits - f.bit_length() if f else 0
        f &= (1 << fbits) - 1
    elif kind < 0.7:
        e = rng.randrange(max(1, bias - 40), min(2 * bias, bias + 40))
        f = rng.randrange(1 << fbits)
    else:
        e = rng.randrange(1, (1 << ebits) - 1)
        f = rng.randrange(1 << fbits)
    return (sign << (width - 1)) | (e << fbits) | f


def edge_values(width):
    f = FORMATS[width]
    p = f['p']
    values = []
    for sign in (0, 1):
        values += [
            encode(width, sign, 0, 0),
            encode(width, sign, 0, f['qmin']),
            encode(width, sign, 0, f['qmax']),
            encode(width, sign, 1, 0),
            encode(width, sign, 10, -1),
            encode(width, sign, 10 ** (p - 1), 1 - p),
            encode(width, sign, 10 ** p - 1, f['qmax']),
            encode(width, sign, 10 ** (p - 1), f['qmin']),
            encode(width, sign, 1, f['qmin']),
            encode(width, sign, 5, -1),
            encode(width, sign, 10 ** p - 1, 0),
            encode(width, sign, 5 * 10 ** (p - 1), -p),
            encode(width, sign, 3, 0),
            encode(width, sign, 1, f['qmax']),
            infinity(width, sign),
            nan(width, sign, 0, 0),
            nan(width, sign, 1, 123),
        ]
    return values


def generate(args):
    rng = random.Random(args.seed)
    lines = []

    def add(*fields):
        lines.append(' '.join(str(x) for x in fields))

    def rm():
        return rng.randrange(5)

    for width in FORMATS:
        edges = edge_values(width)
        for op in ARITH + REL:
            # edge cases against edge cases, then random ones
            pairs = [(a, b) for a in edges for b in edges]
            rng.shuffle(pairs)
            pairs = pairs[:args.count]
            for _ in range(args.count):
                a = random_value(rng, width)
                b = related_value(rng, width, a)
                if rng.randrange(2):
                    a, b = b, a
                pairs.append((a, b))
            for a, b in pairs:
                add(op, width, rm(), '%x' % a, '%x' % b)
        for dest in FORMATS:
            if dest == width:
                continue
            values = edges + [random_value(rng, width)
                              for _ in range(args.count)]
            for a in values:
                add('conv', width, rm(), '%x' % a, dest)
        for name, (bits, signed, _) in INT_TYPES.items():
            values = edges + [random_value(rng, width, 0.05)
                              for _ in range(args.count // 2)]
            # values near the limits of the type
            for limit in (1 << (bits - 1), 1 << bits):
                for delta in (-1, 0, 1):
                    for sign in (0, 1):
                        v = limit + delta
                        digits = len(str(v))
                        if digits <= FORMATS[width]['p']:
                            values.append(encode(width, sign, v, 0))
                            values.append(encode(width, sign, v * 10 + 5, -1))
            for a in values:
                add('toint', width, 0, '%x' % a, name)
            for _ in range(args.count // 2):
                v = rng.choice([
                    rng.randrange(1 << bits),
                    rng.randrange(1 << rng.randint(1, bits)),
                    (1 << bits) - 1, 1 << (bits - 1),
                    (1 << (bits - 1)) - 1, 0, 1
                ])
                if name == 'bool':
                    v = rng.randrange(2)
                add('fromint', width, rm(), '%x' % v, name)

        for name in BINARY:
            for _ in range(args.count):
                add('fromflt', width, rm(), '%x' % random_binary(rng, name),
                    name)
            for a in edges + [random_value(rng, width)
                              for _ in range(args.count)]:
                add('toflt', width, rm(), '%x' % a, name)

    # after the other cases, which therefore do not depend on these
    for fields in libgcc_bug_cases(random.Random('libgcc %d' % args.seed)):
        add(*fields)

    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'cases.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    with open(os.path.join(args.out, 'generate.txt'), 'w') as f:
        f.write('generate --seed %d --count %d\n' % (args.seed, args.count))
    print('%d cases' % len(lines))


# ---------------------------------------------------------------------------
# An exact oracle for the conversions between binary and decimal formats, with
# rational arithmetic, which checks libgcc's results (see the oracle command).


def binary_params(name):
    """(storage width, exponent bits, fraction bits, x87, precision, bias)"""
    width, ebits, fbits = binary_format(name)[:3]
    return width, ebits, fbits, name == X87, fbits + 1, (1 << (ebits - 1)) - 1


def binary_pack(name, sign, biased, significand):
    """The bits of a binary number: significand has precision bits, of which
    the leading (integer) bit is implicit, except in the x87 format."""
    width, ebits, fbits, x87, prec, _ = binary_params(name)
    if x87:
        return (sign << 79) | (biased << 64) | (significand & ((1 << 64) - 1))
    return ((sign << (width - 1)) | (biased << fbits)
            | (significand & ((1 << fbits) - 1)))


def binary_unpack(name, bits):
    """('nan', sign, payload), ('inf', sign), ('zero', sign) or
    ('finite', sign, m, t) for the value m * 2^t; x87 encodings as libgcc
    reads them (the integer bit is that of the significand, except for
    infinities and NaNs, where it is ignored)."""
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    sign_position = 79 if x87 else width - 1
    sign = (bits >> sign_position) & 1
    frac = bits & ((1 << fbits) - 1)
    biased = (bits >> (fbits + (1 if x87 else 0))) & ((1 << ebits) - 1)
    if biased == (1 << ebits) - 1:
        if frac == 0:
            return ('inf', sign)
        return ('nan', sign, frac & ((1 << (fbits - 1)) - 1))
    if x87:
        m = bits & ((1 << 64) - 1)
    else:
        m = frac if biased == 0 else frac | (1 << fbits)
    if m == 0:
        return ('zero', sign)
    return ('finite', sign, m, max(biased, 1) - bias - fbits)


def x87_noncanonical(bits):
    """Whether bits is an x87 unnormal or pseudo-zero: a clear integer bit with
    an exponent that is neither zero nor all ones. libgcc's conversions to
    decimal types assume that the integer bit of these is set (they give,
    e.g., 0E292 for an unnormal of value 2^962, and read an undefined
    __builtin_ctzll(0) for pseudo-zeros); CBMC uses their values."""
    biased = (bits >> 64) & 0x7fff
    return biased not in (0, 0x7fff) and not (bits >> 63) & 1


def binary_ordinal(name, bits):
    """The position of the magnitude of bits among the binary numbers."""
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    if x87:
        return (((bits >> 64) & 0x7fff) << 63) | (bits & ((1 << 63) - 1))
    return bits & ((1 << (width - 1)) - 1)


def binary_from_ordinal(name, sign, ordinal):
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    biased, frac = ordinal >> fbits, ordinal & ((1 << fbits) - 1)
    significand = frac | ((1 << fbits) if biased else 0)
    return binary_pack(name, sign, biased, significand)


def binary_max_ordinal(name):
    """The ordinal of the largest finite number."""
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    return (((1 << ebits) - 1) << fbits) - 1


def round_quotient(n, d, sign, rm):
    """n / d (non-negative) rounded to an integer in the rounding mode rm
    (libgcc's numbering) for a number of sign sign."""
    q, r = divmod(n, d)
    if r == 0:
        return q
    if rm == 0:
        return q + (2 * r > d or (2 * r == d and q % 2 == 1))
    if rm == 4:
        return q + (2 * r >= d)
    if rm == 1:
        return q + sign
    if rm == 2:
        return q + (1 - sign)
    return q


def to_infinity(sign, rm):
    """Whether an overflow gives infinity rather than the largest number."""
    return rm in (0, 4) or (rm == 2 and not sign) or (rm == 1 and sign)


def scaled(n, d, k, base):
    """(n * base^k, d) or (n, d * base^-k)"""
    return (n * base ** k, d) if k >= 0 else (n, d * base ** -k)


def floor_log(n, d, base):
    """floor(log_base(n / d)) for n, d > 0"""
    e = math.floor((n.bit_length() - d.bit_length()) / math.log2(base))
    while True:
        # a / b = n / d / base^e
        a, b = scaled(n, d, -e, base)
        if a < b:
            e -= 1
        elif a >= base * b:
            e += 1
        else:
            return e


def decimal_from_rational(width, sign, n, d, rm):
    """The BID encoding of (-1)^sign * n / d (n, d > 0), as libgcc converts
    binary numbers: an exact result has the exponent closest to 0, an inexact
    one the full precision."""
    f = FORMATS[width]
    p, qmin, qmax = f['p'], f['qmin'], f['qmax']
    g = math.gcd(n, d)
    n, d = n // g, d // g
    twos = (d & -d).bit_length() - 1
    rest = d >> twos
    fives = 0
    while rest % 5 == 0:
        rest //= 5
        fives += 1
    if rest == 1:
        k = max(twos, fives)
        c, q = n * 10 ** k // d, -k
        while c % 10 == 0:
            c //= 10
            q += 1
        digits = floor_log(c, 1, 10) + 1
        # c * 10^q = c * 10^(q - j) * 10^j for 0 <= q - j <= p - digits
        lo, hi = max(q - (p - digits), qmin), min(q, qmax)
        if digits <= p and lo <= hi:
            e = 0 if lo <= 0 <= hi else lo if lo > 0 else hi
            return encode(width, sign, c * 10 ** (q - e), e)
    adjusted = floor_log(n, d, 10)
    q = max(adjusted - p + 1, qmin)
    a, b = scaled(n, d, -q, 10)
    c = round_quotient(a, b, sign, rm)
    if c == 10 ** p:
        c //= 10
        q += 1
    if q > qmax:
        if to_infinity(sign, rm):
            return infinity(width, sign)
        return encode(width, sign, 10 ** p - 1, qmax)
    return encode(width, sign, c, q)


def binary_from_rational(name, sign, n, d, rm):
    """(-1)^sign * n / d (n, d > 0) correctly rounded to the binary format."""
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    emin, emax = 1 - bias, bias
    e = max(floor_log(n, d, 2), emin)
    a, b = scaled(n, d, prec - 1 - e, 2)
    m = round_quotient(a, b, sign, rm)
    if m == 1 << prec:
        m >>= 1
        e += 1
    if e > emax:
        if to_infinity(sign, rm):
            return binary_pack(name, sign, (1 << ebits) - 1, 1 << fbits)
        return binary_pack(name, sign, (1 << ebits) - 2, (1 << prec) - 1)
    biased = e + bias if m >> (prec - 1) else 0
    return binary_pack(name, sign, biased, m)


def align_payload(payload, bits, new_bits):
    """Aligns the most significant bits of a NaN payload."""
    if new_bits >= bits:
        return payload << (new_bits - bits)
    return payload >> (bits - new_bits)


def oracle_from_binary(width, rm, bits, name):
    """The decimal number of format width that bits converts to."""
    f = FORMATS[width]
    v = binary_unpack(name, bits)
    if v[0] == 'nan':
        fbits = binary_format(name)[2]
        payload = align_payload(v[2], fbits - 1, f['payload_bits'])
        return nan(width, v[1], 0,
                   payload if payload < 10 ** (f['p'] - 1) else 0)
    if v[0] == 'inf':
        return infinity(width, v[1])
    if v[0] == 'zero':
        return encode(width, v[1], 0, 0)
    _, sign, m, t = v
    n, d = scaled(m, 1, t, 2)
    return decimal_from_rational(width, sign, n, d, rm)


def oracle_to_binary(width, rm, bits, name):
    """The binary number of format name that the decimal bits converts to, as
    libgcc converts them (to _Float16 via float, rounding first by the
    decimal, then by the binary rounding mode, to nearest)."""
    f = FORMATS[width]
    _, ebits, fbits, x87, prec, bias = binary_params(name)
    sign = bits >> (width - 1)
    combination = (bits >> (width - 6)) & 0x1f
    if combination == 0x1f:
        payload = bits & ((1 << f['payload_bits']) - 1)
        if payload >= 10 ** (f['p'] - 1):
            payload = 0
        aligned = align_payload(payload, f['payload_bits'], fbits - 1)
        return binary_pack(name, sign, (1 << ebits) - 1,
                           (3 << (fbits - 1)) | aligned)
    if combination == 0x1e:
        return binary_pack(name, sign, (1 << ebits) - 1, 1 << fbits)
    _, c, q = decode(width, bits)
    if c == 0:
        return binary_pack(name, sign, 0, 0)
    n, d = scaled(c, 1, q, 10)
    if name != 'f16':
        return binary_from_rational(name, sign, n, d, rm)
    v = binary_unpack('f32', binary_from_rational('f32', sign, n, d, rm))
    if v[0] == 'inf':
        return binary_pack('f16', sign, 0x1f, 1 << 10)
    if v[0] == 'zero':
        return binary_pack('f16', sign, 0, 0)
    n, d = scaled(v[2], 1, v[3], 2)
    return binary_from_rational('f16', sign, n, d, 0)


# Exact results of the operations on decimal numbers, with Python's decimal
# module (an implementation of IEEE 754-2008 decimal arithmetic) for the
# finite numbers, and libgcc's conventions where IEEE 754 or C leave a choice:
# a NaN result is the first NaN operand, quieted, with its sign and its payload
# if canonical (0 otherwise); invalid operations give the positive quiet NaN
# with payload 0; conversions between decimal formats scale NaN payloads by the
# power of ten of the difference in precision; conversions to integer types
# truncate, convert to 32, 64 or 128 bits and then to the destination type,
# and give INT_MIN of that width (signed) or 0 (unsigned) for NaNs and values
# out of range of 32 and 64 bits, and saturate (NaNs by their sign) for 128.

ROUNDING = [decimal.ROUND_HALF_EVEN, decimal.ROUND_FLOOR,
            decimal.ROUND_CEILING, decimal.ROUND_DOWN, decimal.ROUND_HALF_UP]


def context(width, rm):
    """The decimal context of the format width and the rounding mode rm
    (libgcc's numbering)."""
    f = FORMATS[width]
    return decimal.Context(prec=f['p'], rounding=ROUNDING[rm],
                           Emax=f['emax'], Emin=1 - f['emax'], clamp=1,
                           traps=[])


def nan_payload(width, bits):
    """The payload of a NaN, 0 if not canonical."""
    f = FORMATS[width]
    payload = bits & ((1 << f['payload_bits']) - 1)
    return payload if payload < 10 ** (f['p'] - 1) else 0


def is_nan(width, bits):
    return (bits >> (width - 6)) & 0x1f == 0x1f


def quiet_nan(width, bits):
    """bits, a NaN, quieted, with its payload made canonical."""
    return nan(width, bits >> (width - 1), 0, nan_payload(width, bits))


def to_decimal(width, bits):
    """The value of the encoding bits, which is not a NaN, as a Decimal."""
    sign = bits >> (width - 1)
    d = decode(width, bits)
    if d is None:
        return decimal.Decimal('-Infinity' if sign else 'Infinity')
    return decimal.Decimal((sign, tuple(int(x) for x in str(d[1])), d[2]))


def from_decimal(width, value):
    """The encoding of value, a Decimal in the range of the format width; a
    NaN (of an invalid operation) is the positive quiet NaN."""
    if value.is_nan():
        return nan(width, 0, 0, 0)
    sign = 1 if value.is_signed() else 0
    if value.is_infinite():
        return infinity(width, sign)
    _, digits, exponent = value.as_tuple()
    return encode(width, sign, int(''.join(map(str, digits))), exponent)


def exact_arith(op, width, rm, a, b):
    """a op b, rounded in the format width by the rounding mode rm."""
    if is_nan(width, a):
        return quiet_nan(width, a)
    if is_nan(width, b):
        return quiet_nan(width, b)
    ctx = context(width, rm)
    x, y = to_decimal(width, a), to_decimal(width, b)
    r = {'add': ctx.add, 'sub': ctx.subtract, 'mul': ctx.multiply,
         'div': ctx.divide}[op](x, y)
    return from_decimal(width, r)


def exact_relation(op, width, a, b):
    """a op b (0 or 1); NaNs are unordered."""
    if is_nan(width, a) or is_nan(width, b):
        return 1 if op == 'ne' else 0
    c = to_decimal(width, a).compare(to_decimal(width, b))
    return int({'eq': c == 0, 'ne': c != 0, 'lt': c < 0, 'le': c <= 0,
                'gt': c > 0, 'ge': c >= 0}[op])


def exact_conversion(width, rm, a, dest):
    """a, of format width, converted to the decimal format dest."""
    p, p_dest = FORMATS[width]['p'], FORMATS[dest]['p']
    if is_nan(width, a):
        payload = nan_payload(width, a)
        payload = payload * 10 ** (p_dest - p) if p_dest >= p else \
            payload // 10 ** (p - p_dest)
        return nan(dest, a >> (width - 1), 0, payload)
    return from_decimal(dest, context(dest, rm).create_decimal(
        to_decimal(width, a)))


def exact_to_integer(width, a, name):
    """a converted to the integer type name, as an unsigned number of the
    width of the type."""
    bits, signed, _ = INT_TYPES[name]
    sign = a >> (width - 1)
    if name == 'bool':
        return 0 if not is_nan(width, a) and decode(width, a) is not None \
            and decode(width, a)[1] == 0 else 1
    libgcc_bits = 32 if bits <= 32 else 64 if bits <= 64 else 128
    low = -(1 << (libgcc_bits - 1)) if signed else 0
    high = (1 << (libgcc_bits - (1 if signed else 0))) - 1
    d = None if is_nan(width, a) else decode(width, a)
    value = None
    if d is not None:
        _, c, q = d
        magnitude = c * 10 ** q if q >= 0 else c // 10 ** -q
        value = -magnitude if sign else magnitude
    if value is None or not low <= value <= high:
        if libgcc_bits == 128:
            value = low if sign else high
        else:
            value = low
    return value % (1 << bits)


def exact_from_integer(width, rm, a, name):
    """a, the bits of a value of the integer type name, converted to the
    format width."""
    bits, signed, _ = INT_TYPES[name]
    value = a % (1 << bits)
    if name == 'bool':
        value = int(value != 0)
    elif signed and value >> (bits - 1):
        value -= 1 << bits
    return from_decimal(width, context(width, rm).create_decimal(value))


def exact_result(op, width, rm, a, arg):
    """The correct result of a case (see generate), or None if it is not
    modelled (the payloads of NaNs converted to _Float16)."""
    if op in ARITH:
        return exact_arith(op, width, rm, a, int(arg, 16))
    if op in REL:
        return exact_relation(op, width, a, int(arg, 16))
    if op == 'conv':
        return exact_conversion(width, rm, a, int(arg))
    if op == 'toint':
        return exact_to_integer(width, a, arg)
    if op == 'fromint':
        return exact_from_integer(width, rm, a, arg)
    if op == 'fromflt':
        return oracle_from_binary(width, rm, a, arg)
    if op == 'toflt':
        if arg == 'f16' and is_nan(width, a):
            return None
        return oracle_to_binary(width, rm, a, arg)
    raise ValueError(op)


# Known causes of differences between libgcc's results and the exact ones. The
# draft reports of the bugs that are not yet reported are in
# doc/perf-analysis/upstream-reports/ (gcc-libbid-int-min-to-decimal.md,
# gcc-libbid-binary128-to-decimal128-directed-rounding.md and
# gcc-libbid-decimal128-to-binary128-subnormal-rounding.md) on the branch
# perf-analysis/docs of the repository this script was developed in.
LIBGCC_BUGS = {
    'pr128624': 'GCC PR 128624: 2^31 and 2^63 converted to 0 for 32- and '
                '64-bit unsigned types',
    'pr128634': 'GCC PR 128634: 64-bit integers rounded twice when converted '
                'to _Decimal32 (via _Decimal64)',
    'int-min': 'libgcc bug (not yet reported): (_Decimal32)INT_MIN and '
               '(_Decimal64)INT_MIN of an int are NaNs (signed overflow in '
               'bid64_from_int32)',
    'd128-exact-integer': 'libgcc bug (not yet reported): float, double, '
                          'x87 or binary128 to _Decimal128, an exact integer '
                          'above 10^34 rounded toward zero (directed '
                          'rounding) is one ulp too small in magnitude',
    'd128-subnormal': 'libgcc bug (not yet reported): _Decimal128 to '
                      'binary128, a subnormal result in [2^-16446, '
                      '2^-16445) rounded to nearest is the wrong '
                      'neighbour',
    'x87-noncanonical': 'not a rounding bug: libgcc assumes that x87 '
                        'unnormals and pseudo-zeros (which x87 hardware '
                        'rejects as operands) have a set integer bit; the '
                        'exact result is that of their value',
}


def libgcc_bug_cases(rng):
    """Cases (lists of the fields of a line of cases.txt) for the known libgcc
    bugs of LIBGCC_BUGS that the random cases rarely meet, in all rounding
    modes; libgcc gets some of them wrong."""
    cases = []
    # 64-bit integers just below and above a _Decimal32 tie, which _Decimal64
    # rounds to the tie (PR 128634): c * 10^k + 5 * 10^(k - 1) +- j with c of
    # 7 digits, of 19 and 20 digits
    for name, k in (('i64', 12), ('u64', 12), ('u64', 13)):
        high = (1 << 63 if name == 'i64' else 1 << 64) - 1
        for _ in range(4):
            c = rng.randrange(10 ** 6, min(10 ** 7, (high - 10 ** k) //
                                           10 ** k))
            # the digits that the rounding to _Decimal64 removes
            j = rng.randrange(1, 10 ** (k - 9) // 2)
            for v in (c * 10 ** k + 5 * 10 ** (k - 1) - j,
                      c * 10 ** k + 5 * 10 ** (k - 1) + j):
                if name == 'i64' and rng.randrange(2):
                    v = (1 << 64) - v
                for rm in range(5):
                    cases.append(['fromint', 32, rm, '%x' % v, name])
    # the examples of float and double of the description of the bug of
    # exact integers above 10^34
    for name, n in (('f32', 0x10dec << 103), ('f64', 0x1115ff51f5fb << 92)):
        a = binary_from_rational(name, rng.randrange(2), n, 1, 0)
        for rm in range(5):
            cases.append(['fromflt', 128, rm, '%x' % a, name])
    # binary128 integers above 10^34 that are exact 34-digit decimals, n =
    # k * 2^s * 10^j with k * 5^j < 2^113 and k * 2^s < 10^34, of 114 to 127
    # bits (libgcc fails for about a third of them, those of 117, 120, 123
    # or 127 bits), and the example of the description of the bug
    integers = [0x10763048d9f80d935e1aa77e1d95f << 7]
    while len(integers) < 13:
        bits, j, s = rng.randint(114, 127), rng.randint(1, 4), rng.randint(
            0, 14)
        unit = 2 ** s * 10 ** j
        low = max(-(-(1 << (bits - 1)) // unit), -(-10 ** 34 // unit))
        high = min(((1 << bits) - 1) // unit, ((1 << 113) - 1) // 5 ** j,
                   (10 ** 34 - 1) // 2 ** s)
        if low <= high:
            integers.append(rng.randint(low, high) * unit)
    for n in integers:
        a = binary_from_rational('f128', rng.randrange(2), n, 1, 0)
        for rm in range(5):
            cases.append(['fromflt', 128, rm, '%x' % a, 'f128'])
    # the examples of the description of the bug of subnormal results (one
    # rounded down, one up), and the 34-digit decimal numbers around random
    # subnormal binary128 numbers
    for c in (2535293258477612123583382583422255,
              2054114851702009675624553072449140):
        for rm in range(5):
            cases.append(['toflt', 128, rm, '%x' % encode(128, 0, c, -4984),
                          'f128'])
    for _ in range(6):
        bits = rng.randint(1, 112)
        m = rng.randrange(1 << (bits - 1), 1 << bits)
        m &= ~((1 << rng.randrange(bits)) - 1)
        d = 1 << 16494
        q = floor_log(m, d, 10) - 33
        c = m * 10 ** -q // d
        sign = rng.randrange(2)
        for k in (c - 1, c, c + 1, c + 2):
            if not 0 < k < 10 ** 34:
                continue
            a = encode(128, sign, k, q)
            for rm in range(5):
                cases.append(['toflt', 128, rm, '%x' % a, 'f128'])
    return cases


def libgcc_bug(op, width, rm, a, arg, got, expected):
    """The key in LIBGCC_BUGS of the known cause of libgcc's result got where
    the exact result is expected, or None if the difference is not known."""
    if op == 'toint' and arg in ('u32', 'u64'):
        d = None if is_nan(width, a) else decode(width, a)
        bits = 32 if arg == 'u32' else 64
        if d is not None and not d[0] and got == 0:
            _, c, q = d
            value = c * 10 ** q if q >= 0 else c // 10 ** -q
            if value == 1 << (bits - 1):
                return 'pr128624'
    if op == 'fromint':
        bits, signed, _ = INT_TYPES[arg]
        value = a % (1 << bits)
        if arg == 'i32' and value == 1 << 31 and width in (32, 64):
            return 'int-min'
        if arg in ('i64', 'u64') and width == 32:
            if signed and value >> 63:
                value -= 1 << 64
            twice = context(32, rm).create_decimal(
                context(64, rm).create_decimal(value))
            if got == from_decimal(32, twice):
                return 'pr128634'
    if op == 'fromflt' and arg == X87 and x87_noncanonical(a):
        return 'x87-noncanonical'
    if op == 'fromflt' and width == 128:
        v = binary_unpack(arg, a)
        if v[0] == 'finite':
            n, d = scaled(v[2], 1, v[3], 2)
            exact = to_decimal(128, expected)
            toward_zero = rm == 3 or rm == 1 + v[1]
            if d == 1 and n >= 10 ** 34 and exact == n * (-1) ** v[1] and \
                    toward_zero and not is_nan(128, got) and \
                    to_decimal(128, got) == context(128, 3).next_toward(
                        exact, 0):
                return 'd128-exact-integer'
    if op == 'toflt' and width == 128 and arg == 'f128' and rm in (0, 4):
        # the subnormal numbers m * 2^-16494 with a significand m of 49 bits
        ordinals = sorted((binary_ordinal(arg, got),
                           binary_ordinal(arg, expected)))
        if got >> 127 == expected >> 127 and \
                ordinals[1] - ordinals[0] == 1 and \
                1 << 48 <= ordinals[0] < 1 << 49:
            return 'd128-subnormal'
    return None


# ---------------------------------------------------------------------------
# Cases of the conversions between wide binary formats (binary128, x87
# extended) and _Decimal32/_Decimal64 (generate-wide).

def binary_to_decimal_bounds(width, name):
    """The exponents L (2^(L-1) <= |x| < 2^L) beyond which CBMC's circuit
    clamps binary numbers (src/util/decimal_float_bv.cpp,
    binary_to_decimal_range)."""
    f = FORMATS[width]
    margin = 4
    l_max = (10 ** (f['emax'] + 1)).bit_length() + 1 + margin
    l_min = -(10 ** -f['qmin']).bit_length() - 1 - margin
    return l_min, l_max


def binary_near(name, sign, n, d):
    """The binary numbers around n / d: the two nearest and their
    neighbours."""
    below = binary_from_rational(name, 0, n, d, 3)
    o = binary_ordinal(name, below)
    top = binary_max_ordinal(name)
    return [binary_from_ordinal(name, sign, k)
            for k in range(o - 1, o + 3) if 0 < k <= top]


def random_binary_wide(rng, name, l_range=None):
    """A random binary number; with l_range, of an exponent L in it."""
    width, ebits, fbits, x87, prec, bias = binary_params(name)
    sign = rng.randrange(2)
    if l_range is None:
        biased = rng.randrange(1, (1 << ebits) - 1)
    else:
        # 2^(L-1) <= m * 2^(biased - bias - fbits) with m of prec bits
        biased = rng.randint(*l_range) - 1 + bias
    frac = rng.getrandbits(fbits)
    if rng.random() < 0.2:
        # a short significand
        frac &= ~((1 << rng.randrange(fbits)) - 1)
    return binary_pack(name, sign, biased, frac | (1 << fbits))


def from_binary_edges(rng, width, name):
    """Binary numbers for the conversion to the decimal format width."""
    f = FORMATS[width]
    p, qmin, qmax = f['p'], f['qmin'], f['qmax']
    _, ebits, fbits, x87, prec, bias = binary_params(name)
    values = []
    top = binary_max_ordinal(name)
    pb = fbits - 1
    for sign in (0, 1):
        values.append(binary_pack(name, sign, 0, 0))
        values.append(binary_pack(name, sign, (1 << ebits) - 1, 1 << fbits))
        # NaNs: quiet and signalling, with payloads that are canonical or
        # not after the alignment to the decimal payload
        canonical = align_payload(10 ** (p - 1), f['payload_bits'], pb)
        for payload in (0, 1, 1 << (pb - 1), (1 << pb) - 1, canonical,
                        canonical - (1 << max(0, pb - f['payload_bits'])),
                        rng.getrandbits(pb)):
            for quiet in (1, 0):
                if quiet or payload:
                    values.append(binary_pack(
                        name, sign, (1 << ebits) - 1,
                        (1 << fbits) | (quiet << (fbits - 1)) | payload))
        # subnormal, normal, largest numbers
        for k in (1, 2, 3, (1 << fbits) - 1, 1 << fbits, (1 << fbits) + 1,
                  top - 1, top, rng.randrange(1, 1 << fbits)):
            values.append(binary_from_ordinal(name, sign, k))
        # around the overflow threshold (to nearest), the largest finite
        # number and 10^(emax+1), and around half the smallest subnormal
        # number, which also round to it or to zero, and the boundaries of
        # the subnormal numbers
        for n, d in (((10 ** p - 1) * 10 ** qmax, 1),
                     ((2 * 10 ** p - 1) * 10 ** qmax, 2),
                     (10 ** (p + qmax), 1),
                     (1, 2 * 10 ** -qmin), (1, 10 ** -qmin),
                     (3, 2 * 10 ** -qmin), (5, 2 * 10 ** -qmin),
                     (10 ** (p - 1), 10 ** -qmin),
                     (2 * 10 ** (p - 1) - 1, 2 * 10 ** -qmin)):
            values += binary_near(name, sign, n, d)
        # around the exponents beyond which the circuit clamps
        l_min, l_max = binary_to_decimal_bounds(width, name)
        for l in (l_max - 1, l_max, l_max + 1, l_min - 1, l_min, l_min + 1):
            n, d = scaled(1, 1, l - 1, 2)
            values += binary_near(name, sign, n, d)
            values += binary_near(name, sign, 3 * n, 2 * d)
    for _ in range(12):
        sign = rng.randrange(2)
        # ties: (c + 1/2) * 10^q with p digits, and those that are
        # representable, and the numbers around them
        c = rng.randrange(10 ** (p - 1), 10 ** p)
        if rng.randrange(4) == 0:
            c = 10 ** p - 1
        q = rng.randint(qmin, qmax)
        values += binary_near(name, sign, *scaled(2 * c + 1, 2, q, 10))
        q = 0
        while (2 * c + 1) * 5 ** (q + 1) < 1 << prec:
            q += 1
        q = rng.randint(0, q)
        n = (2 * c + 1) * 10 ** q
        values += binary_near(name, sign, n, 2)
        # exact results: short integers and fractions, and integers with
        # trailing zeros
        k = rng.randrange(1, 10 ** rng.randint(1, p))
        j = rng.randint(0, 40)
        if k * 10 ** j < 1 << prec:
            values.append(binary_from_rational(name, sign, k * 10 ** j, 1, 0))
        m = rng.randrange(1, 1 << rng.randint(1, 20)) | 1
        j = rng.randint(1, 30)
        values.append(binary_from_rational(name, sign, m, 1 << j, 0))
        values.append(binary_from_rational(name, sign, 1 << rng.randint(
            50, prec + 20), 1, 0))
    if x87:
        for _ in range(6):
            sign = rng.randrange(2)
            frac = rng.getrandbits(63)
            # pseudo-denormals, pseudo-infinities, pseudo-NaNs, unnormals and
            # pseudo-zeros
            values.append(binary_pack(name, sign, 0, (1 << 63) | frac))
            values.append(binary_pack(name, sign, 0x7fff, 0))
            values.append(binary_pack(name, sign, 0x7fff, frac | 1))
            biased = rng.randrange(1, 0x7fff)
            values.append(binary_pack(name, sign, biased, frac >> 1))
            values.append(binary_pack(name, sign, biased, 0))
    return values


def to_binary_edges(rng, width, name):
    """Decimal numbers of format width for the conversion to a binary
    format."""
    f = FORMATS[width]
    p, qmin, qmax = f['p'], f['qmin'], f['qmax']
    _, ebits, fbits, x87, prec, bias = binary_params(name)
    values = list(edge_values(width))
    for sign in (0, 1):
        for payload in (1, 10 ** (p - 1) - 1, 10 ** (p - 1),
                        (1 << f['payload_bits']) - 1):
            values.append(nan(width, sign, rng.randrange(2), payload))
        values.append(infinity(width, sign) | rng.getrandbits(width - 8))
        values.append(encode(width, sign, 10 ** p - 1, qmin))
        values.append(encode(width, sign, 10 ** (p - 1) - 1, qmin))
        values.append(encode(width, sign, rng.randrange(1, 10 ** p), qmin))
    for _ in range(16):
        sign = rng.randrange(2)
        # binary ties: c * 10^q = (2k + 1) * 2^(E-1) with a k of prec bits,
        # thus the odd part of c * 5^q has prec + 1 bits, and the numbers
        # around them
        q = rng.randint(0, qmax)
        five = 5 ** q
        low = max(1, -(-(1 << prec) // five))
        high = min(10 ** p - 1, ((1 << (prec + 1)) - 1) // five)
        if low <= high:
            c = rng.randint(low, high)
            if c % 2 == 0 and c < high:
                c += 1
            for delta in (-1, 0, 1):
                if 0 < c + delta < 10 ** p:
                    values.append(encode(width, sign, c + delta, q))
        # decimal numbers around binary midpoints
        e = rng.randint(math.floor(qmin * 3.33), math.floor(qmax * 3.32))
        mid_n, mid_d = scaled(2 * rng.getrandbits(prec - 1) +
                              (1 << prec) + 1, 2, e - prec + 1, 2)
        adjusted = floor_log(mid_n, mid_d, 10)
        q = max(adjusted - p + 1, qmin)
        if q <= qmax:
            a, b = scaled(mid_n, mid_d, -q, 10)
            c = a // b
            for k in (c - 1, c, c + 1, c + 2):
                if 0 < k < 10 ** p:
                    values.append(encode(width, sign, k, q))
        # exact binary numbers
        q = rng.randint(0, 40)
        c = rng.randrange(1, 10 ** rng.randint(1, p))
        if c * 5 ** q < 1 << prec and q <= qmax:
            values.append(encode(width, sign, c, q))
        j = rng.randint(1, min(22, p))
        k = rng.randrange(1, 10 ** p // 5 ** j + 1)
        values.append(encode(width, sign, k * 5 ** j, -j))
    return values


def generate_wide(args):
    """Cases of the conversions between _Decimal32/_Decimal64 and the binary
    formats args.binary, edge cases in all rounding modes and random ones."""
    rng = random.Random(args.seed)
    lines = []

    def add(*fields):
        lines.append(' '.join(str(x) for x in fields))

    widths = [int(w) for w in (args.widths or '32,64').split(',')]
    for width in widths:
        for name in args.binary.split(','):
            l_min, l_max = binary_to_decimal_bounds(width, name)
            for a in from_binary_edges(rng, width, name):
                for rm in range(5):
                    add('fromflt', width, rm, '%x' % a, name)
            for _ in range(args.count):
                kind = rng.randrange(3)
                a = random_binary_wide(
                    rng, name,
                    None if kind == 0 else (l_min - 3, l_max + 3)
                    if kind == 1 else (-200, 200))
                add('fromflt', width, rng.randrange(5), '%x' % a, name)
            for a in to_binary_edges(rng, width, name):
                for rm in range(5):
                    add('toflt', width, rm, '%x' % a, name)
            for _ in range(args.count):
                add('toflt', width, rng.randrange(5),
                    '%x' % random_value(rng, width), name)

    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'cases.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    with open(os.path.join(args.out, 'generate.txt'), 'w') as f:
        f.write('generate-wide --seed %d --count %d --binary %s%s\n' %
                (args.seed, args.count, args.binary,
                 ' --widths ' + args.widths if args.widths else ''))
    print('%d cases' % len(lines))


def read_cases(args):
    """The cases of args.out/cases.txt with libgcc's results (args.expected)
    and the exact ones: tuples (op, width, rm, a, arg, libgcc, exact, bug),
    where libgcc is None if there is no native result (x87 cases on other
    hosts), exact is None if the oracle does not model the case, and bug is
    None if the two agree, the key in LIBGCC_BUGS of the known cause of the
    difference, or 'unknown'."""
    with open(os.path.join(args.out, 'cases.txt')) as f1, \
            open(os.path.join(args.out, args.expected)) as f2:
        for line, result in zip(f1, f2):
            op, width, rm, a, arg = line.split()
            width, rm, a = int(width), int(rm), int(a, 16)
            libgcc = None if result.strip() == 'x' else int(result, 16)
            exact = exact_result(op, width, rm, a, arg)
            bug = None
            if libgcc is not None and exact is not None and libgcc != exact:
                bug = libgcc_bug(op, width, rm, a, arg, libgcc, exact) or \
                    'unknown'
            yield op, width, rm, a, arg, libgcc, exact, bug


def oracle_check(args):
    """Compares libgcc's results with the exact ones, and lists the
    differences, by known cause; the exit status is 1 if a difference has no
    known cause."""
    counts = {}
    differences = []
    for op, width, rm, a, arg, libgcc, exact, bug in read_cases(args):
        if libgcc is None or exact is None:
            continue
        key = (op, width, arg if op not in ARITH + REL else '')
        counts.setdefault(key, {})
        counts[key][bug] = counts[key].get(bug, 0) + 1
        if bug:
            differences.append((bug, op, width, rm, a, arg, libgcc, exact))
    for (op, width, arg), n in sorted(counts.items()):
        print('%s %d%s: %d cases, %d differ from the exact result%s' %
              (op, width, ' ' + arg if arg else '', sum(n.values()),
               sum(k for bug, k in n.items() if bug),
               ''.join(', %d %s' % (k, bug) for bug, k in sorted(
                   n.items(), key=lambda x: str(x[0])) if bug)))
    for bug, op, width, rm, a, arg, libgcc, exact in sorted(
            differences, key=lambda d: d[0] != 'unknown'):
        print('%s %s %d rm=%d %x %s: libgcc %x, exact %x' %
              ('DIFF' if bug == 'unknown' else 'LIBGCC ' + bug, op, width, rm,
               a, arg, libgcc, exact))
    total = {}
    for bug, *_ in differences:
        total[bug] = total.get(bug, 0) + 1
    for bug, n in sorted(total.items()):
        print('%d: %s' % (n, LIBGCC_BUGS.get(
            bug, 'differences without a known cause (DIFF)')))
    return 1 if 'unknown' in total else 0


NATIVE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned __int128 u128;
extern void __dfp_set_round(int);
static u128 hex(const char *s)
{
  u128 v = 0;
  for(; *s; ++s)
    v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
  return v;
}
static void put(u128 v)
{
  printf("%llx", (unsigned long long)(v >> 64));
  printf("%016llx\n", (unsigned long long)v);
}
#define DEC(W) _Decimal##W
#define LOAD(T, v) ({ T t_; memcpy(&t_, &(v), sizeof(T)); t_; })
#define BITS(x) ({ u128 b_ = 0; __typeof__(x) x_ = (x); \
  memcpy(&b_, &x_, sizeof(x_)); b_; })
static volatile int sink;
#define ARITH_OP(T)                                                       \
  {                                                                       \
    volatile T a = LOAD(T, av), b = LOAD(T, bv);                          \
    T r;                                                                  \
    if(!strcmp(op, "add")) r = a + b;                                     \
    else if(!strcmp(op, "sub")) r = a - b;                                \
    else if(!strcmp(op, "mul")) r = a * b;                                \
    else if(!strcmp(op, "div")) r = a / b;                                \
    else if(!strcmp(op, "eq")) { put(a == b); continue; }                 \
    else if(!strcmp(op, "ne")) { put(a != b); continue; }                 \
    else if(!strcmp(op, "lt")) { put(a < b); continue; }                  \
    else if(!strcmp(op, "le")) { put(a <= b); continue; }                 \
    else if(!strcmp(op, "gt")) { put(a > b); continue; }                  \
    else if(!strcmp(op, "ge")) { put(a >= b); continue; }                 \
    else abort();                                                         \
    put(BITS(r));                                                         \
  }
#define TO_INT(T)                                                         \
  {                                                                       \
    volatile T a = LOAD(T, av);                                           \
    if(!strcmp(arg, "i8")) put((u128)(unsigned char)(signed char)a);      \
    else if(!strcmp(arg, "u8")) put((unsigned char)a);                    \
    else if(!strcmp(arg, "i16")) put((unsigned short)(short)a);           \
    else if(!strcmp(arg, "u16")) put((unsigned short)a);                  \
    else if(!strcmp(arg, "i32")) put((unsigned)(int)a);                   \
    else if(!strcmp(arg, "u32")) put((unsigned)a);                        \
    else if(!strcmp(arg, "i64")) put((unsigned long long)(long long)a);   \
    else if(!strcmp(arg, "u64")) put((unsigned long long)a);              \
    else if(!strcmp(arg, "i128")) put((u128)(__int128)a);                 \
    else if(!strcmp(arg, "u128")) put((u128)a);                           \
    else if(!strcmp(arg, "bool")) put((_Bool)a);                          \
    else abort();                                                         \
  }
#define FROM_INT(T)                                                       \
  {                                                                       \
    T r;                                                                  \
    if(!strcmp(arg, "i8")) { volatile signed char v = av; r = v; }        \
    else if(!strcmp(arg, "u8")) { volatile unsigned char v = av; r = v; } \
    else if(!strcmp(arg, "i16")) { volatile short v = av; r = v; }        \
    else if(!strcmp(arg, "u16")) { volatile unsigned short v = av; r = v; } \
    else if(!strcmp(arg, "i32")) { volatile int v = av; r = v; }          \
    else if(!strcmp(arg, "u32")) { volatile unsigned v = av; r = v; }     \
    else if(!strcmp(arg, "i64")) { volatile long long v = av; r = v; }    \
    else if(!strcmp(arg, "u64")) { volatile unsigned long long v = av; r = v; } \
    else if(!strcmp(arg, "i128")) { volatile __int128 v = av; r = v; }    \
    else if(!strcmp(arg, "u128")) { volatile u128 v = av; r = v; }        \
    else if(!strcmp(arg, "bool")) { volatile _Bool v = av; r = v; }       \
    else abort();                                                         \
    put(BITS(r));                                                         \
  }
#define CONV(T)                                                           \
  {                                                                       \
    int dest = atoi(arg);                                                 \
    if(dest == 32) { _Decimal32 r = LOAD(T, av); put(BITS(r)); }          \
    else if(dest == 64) { _Decimal64 r = LOAD(T, av); put(BITS(r)); }     \
    else { _Decimal128 r = LOAD(T, av); put(BITS(r)); }                   \
  }
#if defined(__x86_64__) && __LDBL_MANT_DIG__ == 64
// the x87 extended format: 80 bits of the 16 bytes of a long double
#define X87_BITS(x) (BITS(x) & (((u128)1 << 80) - 1))
#define FROM_X87                                                          \
  else if(!strcmp(arg, "f80"))                                            \
  { volatile long double v = LOAD(long double, av); r = v; }
#define TO_X87                                                            \
  else if(!strcmp(arg, "f80")) { long double r = a; put(X87_BITS(r)); }
#else
#define FROM_X87                                                          \
  else if(!strcmp(arg, "f80")) { puts("x"); continue; }
#define TO_X87                                                            \
  else if(!strcmp(arg, "f80")) { puts("x"); continue; }
#endif
#define FROM_FLT(T)                                                       \
  {                                                                       \
    T r;                                                                  \
    if(!strcmp(arg, "f16")) { volatile _Float16 v = LOAD(_Float16, av); r = v; } \
    else if(!strcmp(arg, "f32")) { volatile float v = LOAD(float, av); r = v; } \
    else if(!strcmp(arg, "f64")) { volatile double v = LOAD(double, av); r = v; } \
    FROM_X87                                                              \
    else { volatile _Float128 v = LOAD(_Float128, av); r = v; }           \
    put(BITS(r));                                                         \
  }
#define TO_FLT(T)                                                         \
  {                                                                       \
    volatile T a = LOAD(T, av);                                           \
    if(!strcmp(arg, "f16")) { _Float16 r = a; put(BITS(r)); }             \
    else if(!strcmp(arg, "f32")) { float r = a; put(BITS(r)); }           \
    else if(!strcmp(arg, "f64")) { double r = a; put(BITS(r)); }         \
    TO_X87                                                                \
    else { _Float128 r = a; put(BITS(r)); }                               \
  }
int main(void)
{
  char op[16], a[64], arg[64];
  int width, rm;
  while(scanf("%15s %d %d %63s %63s", op, &width, &rm, a, arg) == 5)
  {
    u128 av = hex(a), bv = strcmp(op, "conv") && strcmp(op, "toint") &&
                                   strcmp(op, "fromint") &&
                                   strcmp(op, "fromflt") && strcmp(op, "toflt")
                               ? hex(arg)
                               : 0;
    __dfp_set_round(rm);
    if(!strcmp(op, "fromflt"))
    {
      if(width == 32) FROM_FLT(_Decimal32)
      else if(width == 64) FROM_FLT(_Decimal64)
      else FROM_FLT(_Decimal128)
    }
    else if(!strcmp(op, "toflt"))
    {
      if(width == 32) TO_FLT(_Decimal32)
      else if(width == 64) TO_FLT(_Decimal64)
      else TO_FLT(_Decimal128)
    }
    else if(!strcmp(op, "toint"))
    {
      if(width == 32) TO_INT(_Decimal32)
      else if(width == 64) TO_INT(_Decimal64)
      else TO_INT(_Decimal128)
    }
    else if(!strcmp(op, "fromint"))
    {
      if(width == 32) FROM_INT(_Decimal32)
      else if(width == 64) FROM_INT(_Decimal64)
      else FROM_INT(_Decimal128)
    }
    else if(!strcmp(op, "conv"))
    {
      if(width == 32) CONV(_Decimal32)
      else if(width == 64) CONV(_Decimal64)
      else CONV(_Decimal128)
    }
    else if(width == 32) ARITH_OP(_Decimal32)
    else if(width == 64) ARITH_OP(_Decimal64)
    else ARITH_OP(_Decimal128)
    __dfp_set_round(0);
  }
  return 0;
}
'''


def native(args):
    src = os.path.join(args.out, 'native.c')
    exe = os.path.join(args.out, 'native')
    with open(src, 'w') as f:
        f.write(NATIVE)
    subprocess.run(args.cc.split() + ['-O0', '-o', exe, src], check=True)
    cmd = (args.run.split() if args.run else []) + [exe]
    with open(os.path.join(args.out, 'cases.txt')) as fin, \
            open(os.path.join(args.out, args.expected), 'w') as fout:
        subprocess.run(cmd, stdin=fin, stdout=fout, check=True)


def c_literal(value, width):
    """A C expression of type unsigned __int128 or unsigned long long."""
    if width <= 64:
        return '0x%xULL' % value
    return '((U128)0x%xULL << 64 | 0x%xULL)' % (value >> 64,
                                                 value & ((1 << 64) - 1))


HEADER = r"""// Generated by scripts/decimal_float_differential.py; the expected results
// are GCC's (libgcc's).
#include <assert.h>
typedef unsigned __int128 U128;
void __dfp_set_round(int);
#define L32(v) (((union { unsigned u; _Decimal32 d; }){.u = (unsigned)(v)}).d)
#define L64(v)                                                                 \
  (((union {                                                                   \
     unsigned long long u;                                                     \
     _Decimal64 d;                                                             \
   }){.u = (unsigned long long)(v)})                                           \
     .d)
#define L128(v) (((union { U128 u; _Decimal128 d; }){.u = (v)}).d)
#define B32(x) ((U128)((union { _Decimal32 d; unsigned u; }){.d = (x)}).u)
#define B64(x)                                                                 \
  ((U128)((union {                                                             \
           _Decimal64 d;                                                       \
           unsigned long long u;                                               \
         }){.d = (x)})                                                         \
     .u)
#define B128(x) (((union { _Decimal128 d; U128 u; }){.d = (x)}).u)
#define LF16(v) (((union { unsigned short u; _Float16 f; }){.u = (v)}).f)
#define LF32(v) (((union { unsigned u; float f; }){.u = (v)}).f)
#define LF64(v) (((union { unsigned long long u; double f; }){.u = (v)}).f)
#define LF128(v) (((union { U128 u; _Float128 f; }){.u = (v)}).f)
#define BF16(x) ((U128)((union { _Float16 f; unsigned short u; }){.f = (x)}).u)
#define BF32(x) ((U128)((union { float f; unsigned u; }){.f = (x)}).u)
#define BF64(x) ((U128)((union { double f; unsigned long long u; }){.f = (x)}).u)
#define BF128(x) (((union { _Float128 f; U128 u; }){.f = (x)}).u)
"""

# the x87 extended format, long double on x86_64 (cbmc --arch x86_64, with a
# model of long double as that format); padding bits are not compared
HEADER_X87 = r"""#define LF80(v) (((union { U128 u; long double f; }){.u = (v)}).f)
#define BF80(x)                                                                \
  ((((union {                                                                  \
      long double f;                                                           \
      U128 u;                                                                  \
    }){.f = (x)})                                                              \
      .u) &                                                                    \
   (((U128)1 << 80) - 1))
"""

UNSIGNED = {
    'i8': 'unsigned char', 'u8': 'unsigned char', 'i16': 'unsigned short',
    'u16': 'unsigned short', 'i32': 'unsigned int', 'u32': 'unsigned int',
    'i64': 'unsigned long long', 'u64': 'unsigned long long',
    'i128': 'unsigned __int128', 'u128': 'unsigned __int128'}


def expression(op, width, arg):
    """The C expression that computes the result from a and b (U128)."""
    load_a = 'L%d(a)' % width
    load_b = 'L%d(b)' % width
    if op in ARITH:
        sym = {'add': '+', 'sub': '-', 'mul': '*', 'div': '/'}[op]
        return 'B%d(%s %s %s)' % (width, load_a, sym, load_b)
    if op in REL:
        sym = {'eq': '==', 'ne': '!=', 'lt': '<', 'le': '<=', 'gt': '>',
               'ge': '>='}[op]
        return '(U128)(%s %s %s)' % (load_a, sym, load_b)
    if op == 'conv':
        return 'B%s((_Decimal%s)%s)' % (arg, arg, load_a)
    if op == 'toint':
        if arg == 'bool':
            return '(U128)(_Bool)%s' % load_a
        return '(U128)(%s)(%s)%s' % (UNSIGNED[arg], INT_TYPES[arg][2], load_a)
    if op == 'fromint':
        return 'B%d((_Decimal%d)(%s)a)' % (width, width, INT_TYPES[arg][2])
    if op == 'fromflt':
        return 'B%d((_Decimal%d)LF%s(a))' % (width, width, arg[1:])
    if op == 'toflt':
        return 'BF%s((%s)%s)' % (arg[1:], binary_format(arg)[3], load_a)
    raise ValueError(op)


def selected(args, op, width, arg):
    """Whether a case is selected by --ops, --widths and --binary."""
    if args.ops and op not in args.ops.split(','):
        return False
    if args.widths and str(width) not in args.widths.split(','):
        return False
    return not (args.binary and op in ('fromflt', 'toflt') and
                arg not in args.binary.split(','))


def header(arg, libgcc_bugs=False):
    """The beginning of a C file of cases; with libgcc_bugs, some of their
    expected results are not libgcc's."""
    text = HEADER
    if libgcc_bugs:
        text = text.replace(
            "// are GCC's (libgcc's).\n",
            "// are the exact ones, which are GCC's (libgcc's) except for "
            "known libgcc bugs.\n")
    return text + (HEADER_X87 if arg == X87 else '')


def compared_cases(args, libgcc_bugs=True):
    """The cases selected by --ops, --widths and --binary that have a native
    and an exact result, in their order: tuples (key, (rm, a, b, exact
    result), bug) with key (op, width, arg or ''), and bug as in read_cases;
    without the cases whose libgcc result differs from the exact one, and
    the conversions of x87 unnormals and pseudo-zeros, unless libgcc_bugs
    holds. Exits if libgcc's result and the exact one of a case
    differ without a known cause, for which the oracle command gives
    details."""
    cases = []
    unknown = 0
    for op, width, rm, a, arg, libgcc, exact, bug in read_cases(args):
        # no native result (x87 cases on other hosts), or not modelled (the
        # payloads of NaNs converted from float to _Float16)
        if libgcc is None or exact is None or \
                not selected(args, op, width, arg):
            continue
        if bug == 'unknown':
            unknown += 1
            print('libgcc and the exact result differ without a known cause: '
                  '%s %d %d %x %s: libgcc %x, exact %x' %
                  (op, width, rm, a, arg, libgcc, exact), file=sys.stderr)
            continue
        # libgcc's results for x87 unnormals and pseudo-zeros are mostly not
        # their values, even where they happen to be
        if not libgcc_bugs and (bug or op == 'fromflt' and arg == X87 and
                                x87_noncanonical(a)):
            continue
        key = (op, width, arg if op not in ARITH + REL else '')
        b = int(arg, 16) if op in ARITH + REL else 0
        cases.append((key, (rm, a, b, exact), bug))
    if unknown:
        sys.exit('%d cases where libgcc and the exact result differ without '
                 'a known cause (see the oracle command)' % unknown)
    return cases


def write_cbmc_files(args):
    """Writes the C files of the cases, with their exact results, and returns
    their paths and numbers of cases, and the numbers of cases with known
    libgcc bugs (by key of LIBGCC_BUGS)."""
    cases = {}
    bugs = {}
    for key, entry, bug in compared_cases(args):
        op, _, arg = key
        if args.symbolic and op in ('fromflt', 'toflt') and \
                binary_format(arg)[0] > args.max_symbolic_binary:
            continue
        cases.setdefault(key, []).append(entry)
        if bug:
            bugs[bug] = bugs.get(bug, 0) + 1

    files = []
    chunks = []
    for (op, width, arg), entries in sorted(cases.items()):
        size = args.chunk or len(entries)
        for n in range(0, len(entries), size):
            chunks.append((op, width, arg, n // size, entries[n:n + size]))
    for op, width, arg, chunk, entries in chunks:
        name = '%s_%d%s%s%s.c' % (op, width, '_' if arg else '', arg,
                                  '_%d' % chunk if args.chunk else '')
        path = os.path.join(args.out, name)
        expr = expression(op, width, arg)
        with open(path, 'w') as f:
            text = header(arg, True)
            if args.preprocessed:
                # without system headers and CBMC's library, which cbmc
                # --arch cannot preprocess on a host of another architecture
                text = text.replace(
                    '#include <assert.h>\n',
                    '#define assert(c) __CPROVER_assert(c, "")\n').replace(
                    'void __dfp_set_round(int);\n',
                    'int __CPROVER_decimal_rounding_mode;\n'
                    'void __dfp_set_round(int mode)\n'
                    '{\n  __CPROVER_decimal_rounding_mode = mode;\n}\n')
            f.write(text)
            if args.symbolic:
                f.write('unsigned nondet_unsigned(void);\n')
                for array, index in (('A', 1), ('B', 2), ('R', 3)):
                    f.write('static const U128 %s[] = {\n' % array)
                    for e in entries:
                        f.write('  %s,\n' % c_literal(e[index], 128))
                    f.write('};\n')
                f.write('static const int M[] = {%s};\n' %
                        ', '.join(str(e[0]) for e in entries))
                f.write('int main(void)\n{\n')
                f.write('  unsigned i = nondet_unsigned();\n')
                f.write('  __CPROVER_assume(i < %d);\n' % len(entries))
                f.write('  U128 a = A[i], b = B[i];\n')
                f.write('  __dfp_set_round(M[i]);\n')
                f.write('  assert(%s == R[i]);\n' % expr)
                f.write('  return 0;\n}\n')
            else:
                f.write('int main(void)\n{\n  U128 a, b;\n')
                for rm, a, b, result in entries:
                    f.write('  __dfp_set_round(%d);\n' % rm)
                    f.write('  a = %s;\n' % c_literal(a, 128))
                    f.write('  b = %s;\n' % c_literal(b, 128))
                    f.write('  assert(%s == %s);\n' %
                            (expr, c_literal(result, 128)))
                f.write('  return 0;\n}\n')
        if args.preprocessed:
            # no system headers: cbmc then need not preprocess, which
            # cbmc --arch cannot do on a host of another architecture
            subprocess.run(['gcc', '-E', '-P', '-o', path[:-1] + 'i', path],
                           check=True)
            path = path[:-1] + 'i'
        files.append((path, len(entries)))
    return files, bugs


def regression_cases(args):
    """Up to args.max_per_group cases per operation, format and type, with
    their exact results; with --libgcc-bugs, also those where libgcc's result
    is not the exact one (so that a native build of the test fails)."""
    cases = {}
    for key, entry, bug in compared_cases(args, args.libgcc_bugs):
        entries = cases.setdefault(key, [])
        if args.sample or len(entries) < args.max_per_group:
            entries.append(entry)
    if args.sample:
        # a random choice of the cases of each group, in their order
        rng = random.Random(args.seed)
        for key, entries in cases.items():
            if len(entries) > args.max_per_group:
                chosen = sorted(rng.sample(range(len(entries)),
                                           args.max_per_group))
                cases[key] = [entries[i] for i in chosen]
    return cases


def write_unit_table(args):
    """C++ tables of the conversions, for unit tests: per group, a vector of
    structs of the rounding mode, the operand and the result, as hexadecimal
    strings."""
    cases = regression_cases(args)
    with open(os.path.join(args.out, 'generate.txt')) as g:
        generate_args = g.read().strip()
    for command in (generate_args,
                    'unit-table --ops %s --max-per-group %d%s%s%s%s' %
                    (args.ops, args.max_per_group,
                     ' --widths ' + args.widths if args.widths else '',
                     ' --binary ' + args.binary if args.binary else '',
                     ' --sample --seed %d' % args.seed
                     if args.sample else '',
                     ' --libgcc-bugs' if args.libgcc_bugs else '')):
        # at most 80 columns
        for line in textwrap.wrap('decimal_float_differential.py ' + command,
                                  77, subsequent_indent='  '):
            print('// ' + line)
    for (op, width, arg), entries in sorted(cases.items()):
        print('static const std::vector<caset> %s_%d_%s = {' %
              (op, width, arg))
        for rm, a, _, result in entries:
            print('  {%d, "%x", "%x"},' % (rm, a, result))
        print('};')


def write_regression_test(args):
    """A regression test (main.c and test.desc in args.dest) with up to
    args.max_per_group cases per operation, format and type."""
    cases = regression_cases(args)
    os.makedirs(args.dest, exist_ok=True)
    total = 0
    with open(os.path.join(args.dest, 'main.c'), 'w') as f:
        f.write('// clang-format off\n')
        with open(os.path.join(args.out, 'generate.txt')) as g:
            generate_args = g.read().strip()
        f.write('// decimal_float_differential.py %s\n' % generate_args)
        f.write('// decimal_float_differential.py regression --ops %s '
                '--max-per-group %d%s%s%s%s%s\n' %
                (args.ops, args.max_per_group,
                 ' --widths ' + args.widths if args.widths else '',
                 ' --binary ' + args.binary if args.binary else '',
                 ' --sample --seed %d' % args.seed if args.sample else '',
                 ' --symbolic' if args.symbolic else '',
                 ' --libgcc-bugs' if args.libgcc_bugs else ''))
        f.write(header(X87 if any(key[2] == X87 for key in cases) else '',
                       args.libgcc_bugs))
        if args.symbolic:
            # each group's operands are chosen by a nondeterministic index
            f.write('unsigned nondet_unsigned(void);\n')
            for n, ((op, width, arg), entries) in enumerate(
                    sorted(cases.items())):
                f.write('// %s %d %s\n' % (op, width, arg))
                f.write('static const U128 A%d[] = {%s};\n' % (n, ', '.join(
                    c_literal(e[1], 128) for e in entries)))
                f.write('static const U128 B%d[] = {%s};\n' % (n, ', '.join(
                    c_literal(e[2], 128) for e in entries)))
                f.write('static const U128 R%d[] = {%s};\n' % (n, ', '.join(
                    c_literal(e[3], 128) for e in entries)))
                f.write('static const int M%d[] = {%s};\n' % (n, ', '.join(
                    str(e[0]) for e in entries)))
        f.write('int main(void)\n{\n')
        f.write('#if defined(__GNUC__) && !defined(__clang__)\n')
        f.write('  U128 a, b;\n')
        for n, ((op, width, arg), entries) in enumerate(sorted(cases.items())):
            expr = expression(op, width, arg)
            f.write('  // %s %d %s\n' % (op, width, arg))
            if args.symbolic:
                f.write('  {\n')
                f.write('    unsigned i = nondet_unsigned();\n')
                f.write('    __CPROVER_assume(i < %d);\n' % len(entries))
                f.write('    a = A%d[i];\n    b = B%d[i];\n' % (n, n))
                f.write('    __dfp_set_round(M%d[i]);\n' % n)
                f.write('    assert(%s == R%d[i]);\n  }\n' % (expr, n))
                total += len(entries)
                continue
            for rm, a, b, result in entries:
                f.write('  __dfp_set_round(%d);\n' % rm)
                f.write('  a = %s;\n' % c_literal(a, 128))
                if op in ARITH + REL:
                    f.write('  b = %s;\n' % c_literal(b, 128))
                f.write('  assert(%s == %s);\n' %
                        (expr, c_literal(result, 128)))
                total += 1
        f.write('#endif\n  return 0;\n}\n// clang-format on\n')
    with open(os.path.join(args.dest, 'test.desc'), 'w') as f:
        # the SMT back-ends take minutes for the circuits of symbolic tests,
        # and the incremental SMT2 back end cannot solve them
        f.write('CORE%s\nmain.c\n\n^EXIT=0$\n^SIGNAL=0$\n' %
                (' thorough-smt-backend no-new-smt' if args.symbolic else ''))
        f.write('^VERIFICATION SUCCESSFUL$\n--\n^warning: ignoring\n--\n'
                '%d cases of decimal floating-point operations with the '
                'results of\nlibgcc, generated by '
                'scripts/decimal_float_differential.py (see the\n'
                'comment in main.c)%s.\n' %
                (total, ', with operands chosen by a nondeterministic index,\n'
                 'so that the solver computes the results'
                 if args.symbolic else ''))
        if args.symbolic:
            f.write('The incremental SMT2 back end (--incremental-smt2-solver)'
                    ' does not support\ndecimal floating-point operations: it'
                    ' does not lower them to bit-vector\noperations, as boolbv'
                    ' and smt2_conv do.\n')
    print('%d cases' % total)


def run_cbmc(args):
    files, bugs = write_cbmc_files(args)
    total = 0
    failed_files = 0

    def run(path):
        cmd = [args.cbmc, path, '--no-standard-checks']
        if args.smt:
            cmd += args.smt.split()
        if args.cbmc_options:
            cmd += args.cbmc_options.split()
        try:
            result = subprocess.run(cmd, capture_output=True, text=True,
                                    timeout=args.timeout)
            return result, result.stdout
        except subprocess.TimeoutExpired:
            return None, 'TIMEOUT'

    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(run, [path for path, _ in files]))
    for (path, n), (result, output) in zip(files, results):
        ok = 'VERIFICATION SUCCESSFUL' in output
        total += n
        if not ok:
            failed_files += 1
            failures = [l for l in output.splitlines() if 'FAILURE' in l]
            print('%s: %d cases: FAILED (%d failing assertions)%s' %
                  (os.path.basename(path), n, len(failures),
                   ' TIMEOUT' if output == 'TIMEOUT' else ''))
            for l in failures[:args.show]:
                print('  ' + l)
            if not failures and output != 'TIMEOUT':
                print('\n'.join(output.splitlines()[-20:]) +
                      '\n' + result.stderr[-2000:])
        else:
            print('%s: %d cases: ok' % (os.path.basename(path), n))
        sys.stdout.flush()
    print('%d cases in %d files, %d files with failures' %
          (total, len(files), failed_files))
    for bug, n in sorted(bugs.items()):
        print('of which %d with the exact result, not libgcc\'s: %s' %
              (n, LIBGCC_BUGS[bug]))
    return 1 if failed_files else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.
                                     RawDescriptionHelpFormatter)
    parser.add_argument('command',
                        choices=['generate', 'generate-wide', 'native',
                                 'oracle', 'cbmc', 'regression',
                                 'unit-table'])
    parser.add_argument('--out', required=True)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--count', type=int, default=100)
    parser.add_argument('--cc', default='gcc')
    parser.add_argument('--run', default='')
    parser.add_argument('--expected', default='expected.txt')
    parser.add_argument('--cbmc', default='cbmc')
    parser.add_argument('--smt', default='')
    parser.add_argument('--symbolic', action='store_true')
    parser.add_argument('--max-symbolic-binary', type=int, default=0,
                        help='widest binary type of symbolic conversions')
    parser.add_argument('--timeout', type=int, default=1800)
    parser.add_argument('--show', type=int, default=5)
    parser.add_argument('--dest', help='directory of the regression test')
    parser.add_argument('--ops', default='',
                        help='comma-separated operations of the regression '
                        'test')
    parser.add_argument('--max-per-group', type=int, default=10)
    parser.add_argument('--widths', default='',
                        help='comma-separated decimal formats of the '
                        'regression test')
    parser.add_argument('--binary', default='',
                        help='comma-separated binary types of the '
                        'conversions (generate-wide: f128,f80)')
    parser.add_argument('--sample', action='store_true',
                        help='choose the cases of each group of the '
                        'regression test at random (with --seed)')
    parser.add_argument('--libgcc-bugs', action='store_true',
                        help='regression, unit-table: include the cases of '
                        'known libgcc bugs (with the exact results)')
    parser.add_argument('--chunk', type=int, default=0,
                        help='at most this many cases per CBMC file')
    parser.add_argument('--preprocessed', action='store_true',
                        help='preprocess the CBMC files (without system '
                        'headers) to .i files')
    parser.add_argument('--cbmc-options', default='',
                        help='further options of CBMC, e.g. "--arch x86_64"')
    parser.add_argument('--jobs', type=int, default=1,
                        help='CBMC runs in parallel')
    args = parser.parse_args()
    if args.command == 'generate':
        generate(args)
    elif args.command == 'generate-wide':
        if not args.binary:
            args.binary = 'f128,' + X87
        generate_wide(args)
    elif args.command == 'oracle':
        sys.exit(oracle_check(args))
    elif args.command == 'native':
        native(args)
    elif args.command == 'regression':
        write_regression_test(args)
    elif args.command == 'unit-table':
        write_unit_table(args)
    else:
        sys.exit(run_cbmc(args))


if __name__ == '__main__':
    main()
