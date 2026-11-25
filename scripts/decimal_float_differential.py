#!/usr/bin/env python3
"""Differential testing of CBMC's decimal floating-point arithmetic.

Generates random and edge-case operands of _Decimal32, _Decimal64 and
_Decimal128 (BID encoding), computes the results of GCC's implementation
(libgcc) by compiling and running a native program, and checks that CBMC
computes the same bit patterns:

  decimal_float_differential.py generate --seed 1 --count 200 --out DIR
      writes DIR/cases.txt
  decimal_float_differential.py native --out DIR [--cc gcc] [--run CMD]
      compiles DIR/native.c with CC and runs it on DIR/cases.txt, which gives
      DIR/expected.txt; CMD, if given, is a prefix for running the binary
      (e.g., a container invocation)
  decimal_float_differential.py regression --out DIR --dest TESTDIR
      [--ops add,sub] [--max-per-group N]
      writes a regression test (TESTDIR/main.c, TESTDIR/test.desc) with at
      most N cases of each operation, format and type
  decimal_float_differential.py cbmc --out DIR --cbmc PATH [--symbolic]
      writes one C file per operation and format, with the operands and
      GCC's results, and runs CBMC on each; with --symbolic, the operands
      are chosen by a nondeterministic index, so that the solver, rather
      than constant propagation, computes the results

Operations: add sub mul div (results compared bit for bit), eq ne lt le gt
ge (0 or 1), conv (between decimal formats), toint (to integer types, as
GCC converts them), fromint (from integer types), fromflt and toflt (from and
to _Float16, float, double and _Float128). Each case uses one of the
five decimal rounding modes of libgcc (__dfp_set_round).

Conversions of out-of-range values to integer types are undefined in C; the
cases include them, with libgcc's results. libgcc's conversions to 32- and
64-bit unsigned types give 0 for 2^31 and 2^63, and its conversion of INT_MIN
(as int) to _Decimal32 and _Decimal64 gives a NaN or garbage; these are bugs
(the values are in range), CBMC gives the correct values, and such cases are
excluded. libgcc converts decimal numbers to _Float16 via float; CBMC does so,
too, but does not model the payloads of NaNs that the conversion from float to
_Float16 gives, so such cases are excluded as well.
"""

import argparse
import os
import random
import subprocess
import sys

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

    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, 'cases.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    with open(os.path.join(args.out, 'generate.txt'), 'w') as f:
        f.write('generate --seed %d --count %d\n' % (args.seed, args.count))
    print('%d cases' % len(lines))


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
#define FROM_FLT(T)                                                       \
  {                                                                       \
    T r;                                                                  \
    if(!strcmp(arg, "f16")) { volatile _Float16 v = LOAD(_Float16, av); r = v; } \
    else if(!strcmp(arg, "f32")) { volatile float v = LOAD(float, av); r = v; } \
    else if(!strcmp(arg, "f64")) { volatile double v = LOAD(double, av); r = v; } \
    else { volatile _Float128 v = LOAD(_Float128, av); r = v; }           \
    put(BITS(r));                                                         \
  }
#define TO_FLT(T)                                                         \
  {                                                                       \
    volatile T a = LOAD(T, av);                                           \
    if(!strcmp(arg, "f16")) { _Float16 r = a; put(BITS(r)); }             \
    else if(!strcmp(arg, "f32")) { float r = a; put(BITS(r)); }           \
    else if(!strcmp(arg, "f64")) { double r = a; put(BITS(r)); }         \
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


def skip_case(op, width, a, arg):
    """libgcc bugs and CBMC limitations, see the module documentation."""
    if op == 'toflt' and arg == 'f16':
        # CBMC does not model the payloads of binary NaNs that a conversion
        # from float to _Float16 gives
        return (a >> (width - 6)) & 0x1f == 0x1f
    if op == 'fromint':
        # INT_MIN gives a NaN (_Decimal32) or garbage (_Decimal64)
        return arg == 'i32' and a == 1 << 31 and width != 128
    if op != 'toint' or arg not in ('u32', 'u64'):
        return False
    d = decode(width, a)
    if d is None or d[0]:
        return False
    _, c, q = d
    bits = 32 if arg == 'u32' else 64
    # the truncated value
    value = c * 10 ** q if q >= 0 else c // 10 ** (-q)
    return value == 1 << (bits - 1)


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
        return 'B%d((_Decimal%d)LF%d(a))' % (width, width, BINARY[arg][0])
    if op == 'toflt':
        return 'BF%d((%s)%s)' % (BINARY[arg][0], BINARY[arg][3], load_a)
    raise ValueError(op)


def write_cbmc_files(args):
    cases = {}
    with open(os.path.join(args.out, 'cases.txt')) as f1, \
            open(os.path.join(args.out, args.expected)) as f2:
        for line, result in zip(f1, f2):
            op, width, rm, a, arg = line.split()
            width = int(width)
            a = int(a, 16)
            if skip_case(op, width, a, arg):
                continue
            if args.symbolic and op in ('fromflt', 'toflt') and \
                    BINARY[arg][0] > args.max_symbolic_binary:
                continue
            key = (op, width, arg if op in ('conv', 'toint', 'fromint',
                                            'fromflt', 'toflt') else '')
            b = int(arg, 16) if op in ARITH + REL else 0
            cases.setdefault(key, []).append(
                (int(rm), a, b, int(result, 16)))

    files = []
    for (op, width, arg), entries in sorted(cases.items()):
        name = '%s_%d%s%s.c' % (op, width, '_' if arg else '', arg)
        path = os.path.join(args.out, name)
        expr = expression(op, width, arg)
        with open(path, 'w') as f:
            f.write(HEADER)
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
        files.append((path, len(entries)))
    return files


def write_regression_test(args):
    """A regression test (main.c and test.desc in args.dest) with up to
    args.max_per_group cases per operation, format and type."""
    cases = {}
    with open(os.path.join(args.out, 'cases.txt')) as f1, \
            open(os.path.join(args.out, args.expected)) as f2:
        for line, result in zip(f1, f2):
            op, width, rm, a, arg = line.split()
            width = int(width)
            if args.ops and op not in args.ops.split(','):
                continue
            if args.widths and str(width) not in args.widths.split(','):
                continue
            a = int(a, 16)
            if skip_case(op, width, a, arg):
                continue
            key = (op, width, arg if op in ('conv', 'toint', 'fromint',
                                            'fromflt', 'toflt') else '')
            b = int(arg, 16) if op in ARITH + REL else 0
            entries = cases.setdefault(key, [])
            if len(entries) < args.max_per_group:
                entries.append((int(rm), a, b, int(result, 16)))

    os.makedirs(args.dest, exist_ok=True)
    total = 0
    with open(os.path.join(args.dest, 'main.c'), 'w') as f:
        f.write('// clang-format off\n')
        with open(os.path.join(args.out, 'generate.txt')) as g:
            generate_args = g.read().strip()
        f.write('// decimal_float_differential.py %s\n' % generate_args)
        f.write('// decimal_float_differential.py regression --ops %s '
                '--max-per-group %d%s%s\n' %
                (args.ops, args.max_per_group,
                 ' --widths ' + args.widths if args.widths else '',
                 ' --symbolic' if args.symbolic else ''))
        f.write(HEADER)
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
    files = write_cbmc_files(args)
    total = 0
    failed_files = 0
    for path, n in files:
        cmd = [args.cbmc, path, '--no-standard-checks']
        if args.smt:
            cmd += args.smt.split()
        try:
            result = subprocess.run(cmd, capture_output=True, text=True,
                                    timeout=args.timeout)
            output = result.stdout
        except subprocess.TimeoutExpired:
            output = 'TIMEOUT'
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
    return 1 if failed_files else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.
                                     RawDescriptionHelpFormatter)
    parser.add_argument('command',
                        choices=['generate', 'native', 'cbmc', 'regression'])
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
    args = parser.parse_args()
    if args.command == 'generate':
        generate(args)
    elif args.command == 'native':
        native(args)
    elif args.command == 'regression':
        write_regression_test(args)
    else:
        sys.exit(run_cbmc(args))


if __name__ == '__main__':
    main()
