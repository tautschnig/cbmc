#!/usr/bin/env python3
"""Worst cases of conversions between _Decimal128 and wide binary formats.

CBMC converts between _Decimal128 (34 decimal digits, BID) and the binary
floating-point formats with 15 exponent bits (IEEE 754 binary128, x87 extended
precision, and the 96-bit long double that CBMC uses for i386) with a table of
truncated powers of ten (src/util/decimal_float_wide_conversion.cpp). This
script computes, exactly, how close the scaled values that the conversion
computes can come to an integer without being one, which gives the number of
bits of the table entries that make the conversion correctly rounded, and
checks the parameters of the circuit (TABLE_WIDTH, FRACTION_BITS,
THRESHOLD_BITS). With --jobs 16, the analysis of the three formats takes
about 3 minutes (5 minutes with --classic).

  decimal_float_worst_cases.py analyse [--formats binary128,x87,binary96]
      [--jobs N] [--classic]
      prints, for both directions and each binary format, the minimum
      distances and the inputs that attain them; with --classic, also the
      distances of binary numbers to the rounding boundaries of _Decimal128
      and of _Decimal128 numbers to those of the binary format
  decimal_float_worst_cases.py self-test
      checks the algorithm against exhaustive enumeration for small formats

The quantity that the circuit needs
-----------------------------------

Binary to decimal: a finite non-zero binary number is m * 2^e with m
normalised to P bits, 2^(P-1) <= m < 2^P (subnormal numbers are normalised
too, with a smaller e). The circuit chooses the decimal exponent
q = floor((e + P - 1) * log10(2)) - 34, so that y = m * 2^e / 10^q satisfies
10^34 <= y < 2 * 10^35 (35 or 36 digits), and computes Y, an approximation of
y from below: y - delta < Y <= y, from a table entry T ~ 10^-q with W bits and
relative error below 2^(1-W), and g fraction bits of the product. It then
needs floor(y) and whether y is an integer. If, for all m, either y is an
integer or the distance of y to the nearest integer is at least eta, and
delta <= 2^-G < eta, then: y is an integer if and only if the fraction of Y
is 0 or at least 1 - 2^-G, and otherwise floor(Y) = floor(y). The script
computes eta for each e (each e is an "instance"), as min over m in
[2^(P-1), 2^P) of the distance of m * A / D to the integers (A / D = 2^e /
10^q in lowest terms), excluding integers, exactly.

Decimal to binary: a finite non-zero _Decimal128 number is C * 10^q with
C < 10^34 < 2^113; the circuit normalises C to C' = C * 2^z with
2^112 <= C' < 2^113, and computes M = C' * 10^q * 2^(P + 1 - 112 - l), where
l = floor(q * log2(10)), so that 2^(P+1) <= M < 2^(P+3); the same argument
applies to M, with the instances being the exponents q.

In both directions, the instances use all integers in [2^(P-1), 2^P)
(respectively [2^112, 2^113)), a superset of the normalised significands that
occur, so the bounds are conservative.

The minimum over an interval of (a * x + b) mod m is computed by a
Euclid-like recursion (min_mod_linear) that is exact; distances to the
integers from below and from above are both computed. This is the same
problem that Lefevre's algorithm (V. Lefevre, An Algorithm that Computes a
Lower Bound on the Distance Between a Segment and Z^2, LIP RR-1997-18)
solves for worst cases of correct rounding, and that Adams (Ryu, PLDI 2018,
minmax_euclid) and Mushtak and Lemire (Fast Number Parsing Without Fallback,
2023, via continued-fraction convergents) solve for binary64; here the
recursion is exact rather than a lower bound, and it handles intervals that do
not start at zero.

The classic worst cases (--classic) are the closest approaches of a binary
number to a rounding boundary of _Decimal128 (a decimal number of 34 digits
or the midpoint of two such numbers), in units of the decimal ulp, and of a
_Decimal128 number to a rounding boundary of the binary format (a binary
number or a midpoint), in units of the binary ulp, over the full exponent
ranges, excluding values exactly at a boundary.
"""

import argparse
import math
import multiprocessing
import sys
from fractions import Fraction

DECIMAL_PRECISION = 34

sys.set_int_max_str_digits(0)

# name: (precision P, emin, emax)
BINARY_FORMATS = {
    'binary128': (113, -16382, 16383),
    'x87': (64, -16382, 16383),
    # the 96-bit long double that CBMC uses for i386: 80 fraction bits and 15
    # exponent bits (ieee_float_spect(80, 15))
    'binary96': (81, -16382, 16383),
}

# the parameters of the circuit: table entries of TABLE_WIDTH bits,
# FRACTION_BITS fraction bits of the scaled value, and the threshold 2^-G
TABLE_WIDTH = 248
FRACTION_BITS = 128
THRESHOLD_BITS = 127
# the smallest power of ten in the table
K_MIN = -5000

# floor(log10(2) * 2^32) and floor(log2(10) * 2^32), as in the circuit
LOG10_2_SCALED = 1292913986
LOG2_10_SCALED = 14267572527


def floor_scaled(x, factor):
    """floor(x * factor / 2^32), as the circuit computes it"""
    return (x * factor) >> 32


def floor_log10_pow2(x):
    """floor(log10(2^x)), exactly"""
    if x >= 0:
        return len(str(1 << x)) - 1
    # 2^-x is not a power of ten: 10^-k >= 2^-x for -k = its number of digits
    return -len(str(1 << -x))


def floor_log2_pow10(q):
    """floor(log2(10^q)), exactly"""
    if q >= 0:
        return (10 ** q).bit_length() - 1
    # 10^-q is not a power of two: 2^-l >= 10^-q for -l = its bit length
    return -((10 ** -q).bit_length())


def min_mod_linear(n, m, a, b):
    """min over 0 <= x < n of (a * x + b) mod m, for n >= 1 and m >= 1.

    The values increase by a between wraps (if 2a <= m): the minimum is b or
    the value right after a wrap, and these values, one per wrap k, are
    (b - k * m) mod a, a linear function of k modulo a. If 2a > m, the values
    decrease by c = m - a between wraps: the minimum is the last value, or the
    last value of a complete run, (b + k * m) mod c. Either way the modulus
    at least halves, and so does the number of points."""
    best = None
    while True:
        a %= m
        b %= m
        best = b if best is None else min(best, b)
        if a == 0 or n == 1:
            return best
        if 2 * a <= m:
            k = (a * (n - 1) + b) // m
            if k == 0:
                return best
            n, m, a, b = k, a, (-m) % a, (b - m) % a
        else:
            c = m - a
            best = min(best, (b - c * (n - 1)) % m)
            if c * (n - 1) <= b:
                return best
            k = (c * (n - 1) - b + m - 1) // m
            n, m, a, b = k, c, m % c, b % c


def min_nonzero_residue(x_lo, n, a, d):
    """min over x in [x_lo, x_lo + n) with a * x mod d != 0 of a * x mod d,
    and an x that attains it; gcd(a, d) == 1. None if there is no such x."""
    if d == 1:
        return None
    a %= d
    if n >= d:
        # a full period: all residues occur
        return 1, x_lo + ((pow(a, -1, d) - x_lo) % d)
    # at most one x with d | x in the interval
    zero = x_lo + ((-x_lo) % d)
    pieces = []
    if zero < x_lo + n:
        pieces = [(x_lo, zero - x_lo), (zero + 1, x_lo + n - zero - 1)]
    else:
        pieces = [(x_lo, n)]
    best = None
    for lo, count in pieces:
        if count <= 0:
            continue
        r = min_mod_linear(count, d, a, a * lo % d)
        if best is None or r < best:
            best = r
    if best is None:
        return None
    # the x with a * x = best (mod d) in the interval
    x = x_lo + ((best * pow(a, -1, d) - x_lo) % d)
    assert x < x_lo + n and a * x % d == best
    return best, x


def distances(x_lo, n, alpha):
    """For y = x * alpha, x in [x_lo, x_lo + n): the minimum distance of a
    non-integer y to the integer below and to the integer above, as
    (Fraction, x) pairs, or None if all y are integers"""
    a, d = alpha.numerator, alpha.denominator
    low = min_nonzero_residue(x_lo, n, a, d)
    high = min_nonzero_residue(x_lo, n, -a, d)
    if low is None:
        return None
    return (Fraction(low[0], d), low[1]), (Fraction(high[0], d), high[1])


def b2d_exponent(e, precision):
    """the decimal exponent q that the circuit chooses for m * 2^e"""
    return floor_scaled(e + precision - 1, LOG10_2_SCALED) - DECIMAL_PRECISION


def b2d_range(fmt):
    precision, emin, emax = BINARY_FORMATS[fmt]
    # normalised subnormal numbers go down to 2^(emin - P + 1)
    e_lo = emin - precision + 1 - (precision - 1)
    e_hi = emax - precision + 1
    return e_lo, e_hi


def b2d_instance(args):
    fmt, e = args
    precision = BINARY_FORMATS[fmt][0]
    q = b2d_exponent(e, precision)
    alpha = Fraction(2) ** e / Fraction(10) ** q
    x_lo, n = 1 << (precision - 1), 1 << (precision - 1)
    y_min = x_lo * alpha
    y_max = (x_lo + n) * alpha
    assert y_min >= 10 ** DECIMAL_PRECISION, (fmt, e, q)
    assert y_max <= 2 * 10 ** (DECIMAL_PRECISION + 1), (fmt, e, q)
    return e, q, y_max, distances(x_lo, n, alpha)


def d2b_exponent(q, precision):
    """the binary scaling: M = C' * 10^q * 2^-t"""
    lam = floor_scaled(q, LOG2_10_SCALED)
    return 112 + lam - (precision + 1)


def d2b_range(fmt):
    precision, emin, emax = BINARY_FORMATS[fmt]
    # q >= q_hi: C * 10^q >= 10^q >= 2^(emax + 1), overflow
    q_hi = 0
    while 10 ** q_hi < 2 ** (emax + 1):
        q_hi += 1
    # q < q_lo: C * 10^q < 10^(34 + q) <= 2^(emin - P) (half the smallest
    # subnormal number), the result is tiny
    q_lo = -(DECIMAL_PRECISION + 1)
    tiny = Fraction(2) ** (emin - precision)
    while Fraction(10) ** (DECIMAL_PRECISION + q_lo - 1) > tiny:
        q_lo -= 1
    # now 10^(34 + q_lo - 1) <= tiny: q_lo - 1 is tiny; the circuit uses the
    # table for all q from K_MIN (clamping smaller ones) to q_hi - 1
    assert q_lo >= K_MIN
    return K_MIN, q_hi - 1


def d2b_instance(args):
    fmt, q = args
    precision = BINARY_FORMATS[fmt][0]
    t = d2b_exponent(q, precision)
    alpha = Fraction(10) ** q / Fraction(2) ** t
    x_lo, n = 1 << 112, 1 << 112
    m_min = x_lo * alpha
    m_max = (x_lo + n) * alpha
    assert m_min >= 2 ** (precision + 1), (fmt, q)
    assert m_max <= 2 ** (precision + 3), (fmt, q)
    return q, t, m_max, distances(x_lo, n, alpha)


def classic_b2d_instance(args):
    """distance of m * 2^e to the rounding boundaries of _Decimal128, in
    units of the decimal ulp"""
    fmt, e = args
    precision = BINARY_FORMATS[fmt][0]
    p = DECIMAL_PRECISION
    lo, hi = 1 << (precision - 1), 1 << precision
    best = None
    # the decimal exponent Q with 10^(p-1) <= m 2^e / 10^Q < 10^p
    big_q = floor_log10_pow2(e + precision - 1) - (p - 1)
    while lo < hi:
        # m < split: exponent big_q
        bound = Fraction(10) ** (big_q + p) / Fraction(2) ** e
        split = min(hi, math.ceil(bound))
        if split > lo:
            # z = 2 m 2^e / 10^Q, boundaries are the integers
            alpha = 2 * Fraction(2) ** e / Fraction(10) ** big_q
            r = distances(lo, split - lo, alpha)
            if r is not None:
                for dist, x in r:
                    cand = (dist / 2, x, e, big_q)
                    if best is None or cand[0] < best[0]:
                        best = cand
        lo = split
        big_q += 1
    return best


def classic_d2b_instance(args):
    """distance of C * 10^q (10^33 <= C < 10^34) to the rounding boundaries of
    the binary format, in units of the binary ulp"""
    fmt, q = args
    precision, emin, emax = BINARY_FORMATS[fmt]
    p = DECIMAL_PRECISION
    lo, hi = 10 ** (p - 1), 10 ** p
    best = None
    scale = Fraction(10) ** q
    while lo < hi:
        v = lo * scale
        big_e = v.numerator.bit_length() - v.denominator.bit_length()
        if Fraction(2) ** big_e > v:
            big_e -= 1
        if big_e > emax:
            break
        e_used = max(big_e, emin)
        split = min(hi, math.ceil(Fraction(2) ** (e_used + 1) / scale))
        if split == lo:
            split = lo + 1
        # half-ulps of the binary format: 2^(E - P)
        alpha = scale / Fraction(2) ** (e_used - precision)
        r = distances(lo, split - lo, alpha)
        if r is not None:
            for dist, x in r:
                cand = (dist / 2, x, q, e_used)
                if best is None or cand[0] < best[0]:
                    best = cand
        lo = split
    return best


def log2(fraction):
    return math.log2(fraction.numerator) - math.log2(fraction.denominator)


def analyse(formats, jobs, classic):
    ok = True
    with multiprocessing.Pool(jobs) as pool:
        for fmt in formats:
            precision = BINARY_FORMATS[fmt][0]
            check_log_formulas(fmt)
            e_lo, e_hi = b2d_range(fmt)
            results = pool.map(
                b2d_instance, [(fmt, e) for e in range(e_lo, e_hi + 1)],
                chunksize=64)
            ok &= report('binary to decimal', fmt, 'e', results,
                         lambda x, e, q: f'm = {x:#x}, e = {e}, q = {q}')
            q_lo, q_hi = d2b_range(fmt)
            results = pool.map(
                d2b_instance, [(fmt, q) for q in range(q_lo, q_hi + 1)],
                chunksize=64)
            ok &= report('decimal to binary', fmt, 'q', results,
                         lambda x, q, t: f"C' = {x}, q = {q}, t = {t}")
            ks = sorted({-b2d_exponent(e, precision)
                         for e in range(e_lo, e_hi + 1)} |
                        set(range(q_lo, q_hi + 1)))
            print(f'  table indices (10^k): {ks[0]} .. {ks[-1]}')
            if classic:
                results = [r for r in pool.map(
                    classic_b2d_instance,
                    [(fmt, e) for e in range(e_lo, e_hi + 1)],
                    chunksize=64) if r is not None]
                best = min(results, key=lambda r: r[0])
                print(f'  classic binary to decimal: distance '
                      f'2^{log2(best[0]):.2f} decimal ulp at '
                      f'm = {best[1]:#x}, e = {best[2]} (value '
                      f'm * 2^e, decimal exponent {best[3]})')
                results = [r for r in pool.map(
                    classic_d2b_instance,
                    [(fmt, q) for q in range(q_lo, q_hi + 1)],
                    chunksize=64) if r is not None]
                best = min(results, key=lambda r: r[0])
                print(f'  classic decimal to binary: distance '
                      f'2^{log2(best[0]):.2f} binary ulp at '
                      f'C = {best[1]}, q = {best[2]} (binary exponent '
                      f'{best[3]})')
            sys.stdout.flush()
    print('all parameters sufficient' if ok else 'PARAMETERS INSUFFICIENT')
    return ok


def check_log_formulas(fmt):
    e_lo, e_hi = b2d_range(fmt)
    precision = BINARY_FORMATS[fmt][0]
    for e in range(e_lo, e_hi + 1):
        x = e + precision - 1
        assert floor_scaled(x, LOG10_2_SCALED) == floor_log10_pow2(x), x
    q_lo, q_hi = d2b_range(fmt)
    for q in range(q_lo, q_hi + 1):
        assert floor_scaled(q, LOG2_10_SCALED) == floor_log2_pow10(q), q


def report(direction, fmt, var, results, describe):
    precision = BINARY_FORMATS[fmt][0]
    low = high = None
    count = exact = 0
    y_max = 0
    for v, w, ymax, r in results:
        count += 1
        y_max = max(y_max, ymax)
        if r is None:
            exact += 1
            continue
        (dl, xl), (dh, xh) = r
        if low is None or dl < low[0]:
            low = (dl, xl, v, w)
        if high is None or dh < high[0]:
            high = (dh, xh, v, w)
    eta = min(low[0], high[0])
    # 2^-G < eta, and delta <= y_max * 2^(1 - W) + 2^-g <= 2^-G with g = G + 1
    big_g = math.floor(-log2(eta)) + 1
    if Fraction(1, 2 ** big_g) >= eta:
        big_g += 1
    w_bits = 1
    while y_max * Fraction(1, 2 ** (w_bits - 1)) > Fraction(1, 2 ** (big_g + 1)):
        w_bits += 1
    print(f'{direction}, {fmt} (P = {precision}): {count} instances '
          f'({var} = {results[0][0]} .. {results[-1][0]}), {exact} exact')
    print(f'  below an integer: 2^{log2(low[0]):.4f} at '
          f'{describe(low[1], low[2], low[3])}')
    print(f'  above an integer: 2^{log2(high[0]):.4f} at '
          f'{describe(high[1], high[2], high[3])}')
    print(f'  largest scaled value 2^{log2(y_max):.4f}; G = {big_g}, '
          f'g = {big_g + 1}, W >= {w_bits}')
    # the parameters of src/util/decimal_float_wide_conversion.cpp
    delta = y_max * Fraction(1, 2 ** (TABLE_WIDTH - 1)) + Fraction(
        1, 2 ** FRACTION_BITS)
    threshold = Fraction(1, 2 ** THRESHOLD_BITS)
    ok = delta <= threshold < eta
    print(f'  W = {TABLE_WIDTH}, g = {FRACTION_BITS}, G = {THRESHOLD_BITS}: '
          f'error <= 2^{log2(delta):.4f}, threshold 2^-{THRESHOLD_BITS}, '
          f'distance >= 2^{log2(eta):.4f}: {"OK" if ok else "FAILED"}')
    return ok


def self_test():
    """compare the instance minima with exhaustive enumeration for small
    parameters"""
    import random
    rng = random.Random(1)
    for _ in range(20000):
        m = rng.randint(1, 500)
        n = rng.randint(1, 600)
        a = rng.randrange(m)
        b = rng.randrange(m)
        assert min_mod_linear(n, m, a, b) == min(
            (a * x + b) % m for x in range(n))
    for _ in range(3000):
        num = rng.randint(1, 10 ** rng.randint(1, 8))
        den = rng.randint(1, 10 ** rng.randint(1, 8))
        alpha = Fraction(num, den)
        x_lo = rng.randint(1, 5000)
        n = rng.randint(1, 3000)
        r = distances(x_lo, n, alpha)
        fracs = [(x * alpha) - math.floor(x * alpha)
                 for x in range(x_lo, x_lo + n)]
        nonzero = [f for f in fracs if f != 0]
        if not nonzero:
            assert r is None
            continue
        (dl, xl), (dh, xh) = r
        assert dl == min(nonzero), (alpha, x_lo, n)
        assert dh == min(1 - f for f in nonzero), (alpha, x_lo, n)
        assert x_lo <= xl < x_lo + n and x_lo <= xh < x_lo + n
        assert xl * alpha - math.floor(xl * alpha) == dl
        assert math.ceil(xh * alpha) - xh * alpha == dh
    print('self-test passed')


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    a = sub.add_parser('analyse')
    a.add_argument('--formats', default='binary128,x87,binary96')
    a.add_argument('--jobs', type=int, default=8)
    a.add_argument('--classic', action='store_true')
    sub.add_parser('self-test')
    args = parser.parse_args()
    if args.command == 'analyse':
        sys.exit(0 if analyse(args.formats.split(','), args.jobs,
                              args.classic) else 1)
    elif args.command == 'self-test':
        self_test()


if __name__ == '__main__':
    main()
