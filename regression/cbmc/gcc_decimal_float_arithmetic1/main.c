#include <assert.h>

#if defined(__GNUC__) && !defined(__clang__)
// The bit pattern of a _Decimal64 (BID encoding, as GCC uses on x86-64 and
// AArch64).
static unsigned long long bits(_Decimal64 x)
{
  union
  {
    _Decimal64 d;
    unsigned long long u;
  } u = {.d = x};
  return u.u;
}

void __dfp_set_round(int);
#  ifdef __CPROVER__
_Decimal64 nondet_decimal64(void);
int nondet_int(void);
#  else
#    define __CPROVER_assume(c)                                                \
      do                                                                       \
      {                                                                        \
        if(!(c))                                                               \
          return 1;                                                            \
      } while(0)
static _Decimal64 nondet_decimal64(void)
{
  static int i;
  static const _Decimal64 v[] = {1.5dd, -2.25dd, 1.5dd};
  return v[i++ % 3];
}
static int nondet_int(void)
{
  return 12345;
}
#  endif
#endif

int main(void)
{
#if defined(__GNUC__) && !defined(__clang__)
  // constants, as computed by constant propagation
  assert(1.dd / 3.dd == 0.3333333333333333dd);
  assert(bits(1.dd / 4.dd) == bits(25E-2dd)); // the exact result's exponent
  assert(bits(1.50dd * 2) == bits(300E-2dd));
  assert(bits(1.0dd + 1.00dd) == bits(200E-2dd));
  assert(1.0dd == 1.00dd); // members of a cohort
  assert(-0.dd == 0.dd && bits(-0.dd) != bits(0.dd));
  assert(bits(1.dd - 1.dd) == bits(0.dd));
  _Decimal128 nan = 0.dl / 0.dl;
  assert(nan != nan && !(nan < nan) && !(nan == nan));
  assert(1.dl / 0.dl > 9.999999999999999999999999999999999E6144dl);
  assert(9.999999999999999E384dd * 10 == 1.dd / 0.dd); // overflow

  // conversions
  _Decimal32 f = 7;
  assert((int)(f * 2.5df) == 17);
  assert((int)-2.9dd == -2);
  assert((unsigned char)300.dd == 44); // as GCC
  assert((_Decimal32)1234567.5dd == 1234568.df);
  assert((_Decimal128)0.1dd == 0.1dl);
  assert((_Bool)nan && !(_Bool)-0.dd);

  // compound assignments and increments
  f++;
  assert(f == 8);
  f += 2;
  assert(f == 10.df);
  int i = 7;
  i += 1.5dd;
  assert(i == 8);
  i *= 0.5dd;
  assert(i == 4);

  // rounding modes (GCC folds constant expressions with the default
  // rounding mode)
  _Decimal64 one = 1, three = 3, half = 0.5000000000000005dd;
  __dfp_set_round(1); // downward
  assert(-one / three == -0.3333333333333334dd);
  __dfp_set_round(2); // upward
  assert(one / three == 0.3333333333333334dd);
  __dfp_set_round(3); // toward zero
  assert(-one / three == -0.3333333333333333dd);
  __dfp_set_round(4); // to nearest, ties away from zero
  assert(half + 1 == 1.500000000000001dd);
  __dfp_set_round(0);
  assert(half + 1 == 1.500000000000000dd);

  // the same with non-constant operands, which the solver computes
  _Decimal64 x = nondet_decimal64(), y = nondet_decimal64();
  __CPROVER_assume(bits(x) == bits(1.5dd) && bits(y) == bits(-2.25dd));
  assert(x + y == -0.75dd);
  assert(x * y == -3.375dd);
  assert(x / y == -0.6666666666666667dd);
  assert(x > y && y < x && x != y && !(x == y));
  assert((long long)(y * 1000) == -2250);

  // any member of the cohort of 1.5 (15E-1, 150E-2, ...)
  _Decimal64 c = nondet_decimal64();
  __CPROVER_assume(c == 1.5dd);
  assert(c + c == 3);
  assert(bits(c) == bits(15E-1dd) || bits(c - 1.5dd) != bits(0E-1dd));

  // x is a NaN if and only if it does not compare equal to itself
  _Decimal64 z = nondet_decimal64();
  assert((z != z) == __builtin_isnan(z));
  if(z == z)
    assert(z - z == 0 || z + z == z); // finite or infinite

  int n = nondet_int();
  __CPROVER_assume(n > -1000000 && n < 1000000);
  _Decimal64 d = n;
  assert((int)d == n);
  assert(d + 1 > d);
#endif
  return 0;
}
