#include <assert.h>

// The types and intrinsics that GCC declares at `#pragma GCC aarch64
// "arm_sve.h"` (also "arm_sme.h" and "arm_neon_sve_bridge.h", GCC 14 and
// later) must type check. Nothing here is called, so there are no properties
// for the intrinsics. (GCC itself needs -march=armv9-a+sve2+sme2 to compile
// this file.)
#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__) &&        \
  __GNUC__ >= 10
#  include <arm_sve.h>
#  if __GNUC__ >= 14
#    include <arm_neon_sve_bridge.h>
#    include <arm_sme.h>
#  endif
// glibc's math.h declares SVE vector math functions, with __SVFloat64_t
#  include <math.h>

svint8_t tuples(svint8_t a, svint8_t b)
{
  svint8x2_t pair = svcreate2_s8(a, b);
  svfloat64x4_t quad = svundef4_f64();
  (void)quad;
  return svget2_s8(pair, 1);
}

svbool_t patterns(const void *p)
{
  svprfb(svptrue_b8(), p, SV_PLDL1KEEP);
  return svptrue_pat_b16(SV_VL16);
}

svfloat16_t scalars(__fp16 h, _Bool b, int c)
{
  svbool_t pg = svdup_n_b32(b);
  svfloat16_t v = svdup_n_f16(h);
  return c ? svadd_f16_m(pg, v, v) : v;
}

#  if __GNUC__ >= 14
svint8_t bridge(svint8_t a, int8x16_t n)
{
  return svset_neonq_s8(a, n);
}

void za(void) __arm_streaming __arm_inout("za")
{
  svzero_za();
}

svcount_t counter(void) __arm_streaming
{
  return svptrue_c8();
}
#  endif

#  if __GNUC__ >= 15
svmfloat8_t fp8(mfloat8_t x)
{
  return svdup_n_mf8(x);
}
#  endif
#endif

int main(void)
{
  return 0;
}
