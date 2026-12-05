// Loads and stores of two vectors with __builtin_neon_* builtins as Clang 21's
// <arm_neon.h> makes them, with the types of Clang's <arm_vector_types.h>.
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
typedef struct int32x4x2_t
{
  int32x4_t val[2];
} int32x4x2_t;

int main(void)
{
  // vld1q_s32_x2, vst1q_s32_x2: two vectors
  int32_t w[8] = {0, 1, 2, 3, 4, 5, 6, 7};
  int32x4x2_t pair;
  __builtin_neon_vld1q_x2_v(&pair, w, 34);
  __CPROVER_assert(pair.val[1][0] == 4, "vld1q_s32_x2");
  int32_t w2[8];
  __builtin_neon_vst1q_x2_v(
    w2,
    __builtin_bit_cast(int8x16_t, pair.val[0]),
    __builtin_bit_cast(int8x16_t, pair.val[1]),
    34);
  __CPROVER_assert(w2[7] == 7 && w2[3] == 3, "vst1q_s32_x2");

  // vdups_laneq_s32: a lane as a scalar
  __CPROVER_assert(
    __builtin_bit_cast(
      int32_t, __builtin_neon_vdups_laneq_i32(pair.val[0], 2)) == 2,
    "vdups_laneq_s32");

  return 0;
}
