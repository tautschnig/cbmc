#include <assert.h>

// GCC's AArch64 intrinsics headers use built-in types (such as __Int8x8_t and
// __mfp8) and the tuple types (such as int8x8x2_t) that
// `#pragma GCC aarch64 "arm_neon.h"` declares. Clang's headers are different.
#if defined(__aarch64__) && defined(__GNUC__) && !defined(__clang__)
#  include <arm_acle.h>
#  include <arm_bf16.h>
#  include <arm_fp16.h>
#  include <arm_neon.h>

int main()
{
  // intrinsics that the header defines in C
  uint32x4_t v = vdupq_n_u32(1);
  assert(vgetq_lane_u32(v, 0) == 1);
  uint32x4_t w = vaddq_u32(v, vdupq_n_u32(41));
  assert(vgetq_lane_u32(w, 3) == 42);
  uint8x8_t m = vtst_u8(vdup_n_u8(6), vdup_n_u8(2));
  assert(vget_lane_u8(m, 7) == 0xff);
  uint32x4_t e = vceqq_u32(v, w);
  assert(vgetq_lane_u32(e, 1) == 0);

  // types
  int8x8x2_t pair;
  pair.val[1] = vdup_n_s8(-1);
  assert(vget_lane_s8(pair.val[1], 0) == -1);
  assert(sizeof(int8x8x2_t) == 16 && _Alignof(int8x8x2_t) == 8);
  assert(sizeof(float32x4x4_t) == 64);
  assert(sizeof(poly128_t) == 16);
  assert(sizeof(float16_t) == 2 && sizeof(bfloat16_t) == 2);
#  if __GNUC__ >= 14
  // GCC 12 and 13 define it only for LS64
  assert(sizeof(data512_t) == 64);
#  endif
#  if __GNUC__ >= 15
  assert(sizeof(mfloat8_t) == 1 && sizeof(mfloat8x16x2_t) == 32);
#  endif

  return 0;
}
#else
int main()
{
  return 0;
}
#endif
