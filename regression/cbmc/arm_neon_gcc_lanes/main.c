#include <assert.h>

#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__)
#  include <arm_neon.h>

int main()
{
  // GCC implements vcombine and (before GCC 15) vget_low/vget_high with
  // built-in functions, and GCC 13 and later declare vreinterpret (and GCC 15
  // and later vget_low/vget_high) only when processing arm_neon.h's pragma.
  uint8x16_t a = vcombine_u8(
    vcreate_u8(0x0807060504030201ull), vcreate_u8(0x100f0e0d0c0b0a09ull));
  assert(vgetq_lane_u8(a, 0) == 1 && vgetq_lane_u8(a, 15) == 16);

  uint32x4_t u = vreinterpretq_u32_u8(a);
  assert(vgetq_lane_u32(u, 0) == 0x04030201u);
  assert(vgetq_lane_u32(u, 3) == 0x100f0e0du);

  uint8x8_t lo = vget_low_u8(a);
  uint8x8_t hi = vget_high_u8(a);
  assert(vget_lane_u8(lo, 7) == 8 && vget_lane_u8(hi, 0) == 9);

  float32x4_t f = vdupq_n_f32(1.0f);
  assert(vgetq_lane_u32(vreinterpretq_u32_f32(f), 2) == 0x3f800000u);

  int64x2_t c = vcombine_s64(vcreate_s64(1), vcreate_s64(-2));
  assert(vgetq_lane_s64(c, 1) == -2);
  assert(vget_lane_s64(vget_high_s64(c), 0) == -2);

  return 0;
}
#else
int main()
{
  return 0;
}
#endif
