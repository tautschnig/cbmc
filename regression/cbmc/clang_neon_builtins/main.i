// Calls of __builtin_neon_* builtins as Clang 21's <arm_neon.h> makes them
// (little-endian), with the vector types of Clang's <arm_vector_types.h>.
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef float float32_t;

typedef __attribute__((neon_vector_type(8))) int8_t int8x8_t;
typedef __attribute__((neon_vector_type(16))) int8_t int8x16_t;
typedef __attribute__((neon_vector_type(8))) uint16_t uint16x8_t;
typedef __attribute__((neon_vector_type(4))) int32_t int32x4_t;
typedef __attribute__((neon_vector_type(2))) int64_t int64x2_t;
typedef __attribute__((neon_vector_type(2))) float32_t float32x2_t;

int main(void)
{
  int32_t a[4] = {1, 2, 3, 4};

  // vld1q_s32, vgetq_lane_s32, vsetq_lane_s32
  int32x4_t v = __builtin_bit_cast(int32x4_t, __builtin_neon_vld1q_v(a, 34));
  __CPROVER_assert(
    __builtin_bit_cast(
      int32_t,
      __builtin_neon_vgetq_lane_i32(__builtin_bit_cast(int32x4_t, v), 3)) == 4,
    "vgetq_lane_s32");
  v = __builtin_bit_cast(
    int32x4_t,
    __builtin_neon_vsetq_lane_i32(7, __builtin_bit_cast(int32x4_t, v), 0));
  __CPROVER_assert(v[0] == 7 && v[1] == 2, "vsetq_lane_s32");

  // vst1q_s32, vst1q_lane_s32
  int32_t b[4];
  __builtin_neon_vst1q_v(b, __builtin_bit_cast(int8x16_t, v), 34);
  __CPROVER_assert(b[0] == 7 && b[3] == 4, "vst1q_s32");
  int32_t c = 0;
  __builtin_neon_vst1q_lane_v(&c, __builtin_bit_cast(int8x16_t, v), 2, 34);
  __CPROVER_assert(c == 3, "vst1q_lane_s32");

  // vld1q_lane_u16, vld1q_dup_u16
  uint16_t h = 0xabcd;
  uint16x8_t u = {0};
  u = __builtin_bit_cast(
    uint16x8_t,
    __builtin_neon_vld1q_lane_v(&h, __builtin_bit_cast(int8x16_t, u), 5, 49));
  __CPROVER_assert(u[5] == 0xabcd && u[4] == 0, "vld1q_lane_u16");
  u = __builtin_bit_cast(uint16x8_t, __builtin_neon_vld1q_dup_v(&h, 49));
  __CPROVER_assert(u[0] == 0xabcd && u[7] == 0xabcd, "vld1q_dup_u16");

  // vld1_f32, vget_lane_f32: a 64-bit vector
  float32_t f[2] = {1.5f, -2.0f};
  float32x2_t fv = __builtin_bit_cast(float32x2_t, __builtin_neon_vld1_v(f, 9));
  __CPROVER_assert(
    __builtin_neon_vget_lane_f32(fv, 1) == -2.0f, "vget_lane_f32");

  // a 64-bit lane of a vector of bytes (lanes are in memory order)
  int64x2_t l = {-1, 7};
  __CPROVER_assert(
    __builtin_neon_vgetq_lane_i8(__builtin_bit_cast(int8x16_t, l), 8) == 7,
    "vgetq_lane_s8");

  // a store beyond the end of an array
  int32_t small[3];
  __builtin_neon_vst1q_v(small, __builtin_bit_cast(int8x16_t, v), 34);

  // a builtin without semantics
  int32x4_t d = __builtin_bit_cast(
    int32x4_t,
    __builtin_neon_vabdq_v(
      __builtin_bit_cast(int8x16_t, v), __builtin_bit_cast(int8x16_t, v), 34));
  (void)d;

  return 0;
}
