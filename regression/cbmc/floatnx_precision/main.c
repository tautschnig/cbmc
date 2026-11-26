#define _GNU_SOURCE
#include <assert.h>
#include <float.h>
#include <math.h>

#if defined(__GNUC__) && !defined(__clang__)
// ISO/IEC TS 18661-3, GCC: _Float32x is binary64, _Float64x has the format of
// long double where that is wider than double (the x87 extended format on
// x86, binary128 on AArch64).
_Float32x gx = 1.0f32x / 3;
_Float64x gy = 1.0f64x / 3;
#endif

int main(void)
{
#if defined(__GNUC__) && !defined(__clang__)
  assert(sizeof(_Float32x) == sizeof(double));
  assert(sizeof(1.0f32x) == sizeof(double));
  assert(gx == 1.0 / 3);

  _Float32x x = 16777217; // 2^24 + 1: exact in binary64, not in binary32
  assert(x - 16777216 == 1);
  long long i = x;
  assert(i == 16777217);

  if(sizeof(long double) > sizeof(double))
  {
    assert(sizeof(_Float64x) == sizeof(long double));
    assert(sizeof(1.0f64x) == sizeof(long double));
    assert(gy == 1.0L / 3);

    _Float64x y = 9007199254740993LL; // 2^53 + 1: not exact in binary64
    assert(y - 9007199254740992.0L == 1);
    double d = y;
    assert(d == 9007199254740992.0);
    long double ld = y;
    assert(ld == y);
  }

#  ifdef HUGE_VAL_F32X
  assert(HUGE_VAL_F32X > DBL_MAX);
  assert(isinf(HUGE_VAL_F64X));
#  endif
#endif
  return 0;
}
