// Clang's <arm_neon.h> implements the intrinsics with __builtin_neon_*
// builtins, which it passes vectors of its neon_vector_type types (bit-cast
// with __builtin_bit_cast) and a type code. goto-cc type-checks the bodies of
// all intrinsics of the header.
#include <arm_neon.h>

int32x4_t add(int32x4_t a, int32x4_t b)
{
  return vaddq_s32(a, b);
}

int32x4_t absolute_difference(int32x4_t a, int32x4_t b)
{
  return vabdq_s32(a, b);
}

int32_t lane(int32x4_t a)
{
  return vgetq_lane_s32(a, 3);
}

float32x4_t load(const float32_t *p)
{
  return vld1q_f32(p);
}

int main(void)
{
  _Static_assert(sizeof(int8x8_t) == 8, "64-bit vector");
  _Static_assert(sizeof(float32x4_t) == 16, "128-bit vector");
  _Static_assert(sizeof(poly16x8_t) == 16, "128-bit polynomial vector");
  _Static_assert(sizeof(int32x4x2_t) == 32, "tuple of two vectors");
  _Static_assert(sizeof(vgetq_lane_s32(vdupq_n_s32(0), 0)) == 4, "a lane");
  return 0;
}
