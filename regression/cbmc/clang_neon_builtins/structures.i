// Loads and stores of multiple structures (vld2 to vld4, vst2 to vst4) with
// __builtin_neon_* builtins as Clang 21's <arm_neon.h> makes them
// (little-endian), with the types of Clang's <arm_vector_types.h>. The values
// are those that clang 21 computes for the intrinsics named in the comments.
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef float float32_t;

typedef __attribute__((neon_vector_type(8))) int8_t int8x8_t;
typedef __attribute__((neon_vector_type(16))) int8_t int8x16_t;
typedef __attribute__((neon_vector_type(1))) int64_t int64x1_t;
typedef __attribute__((neon_vector_type(4))) uint16_t uint16x4_t;
typedef __attribute__((neon_vector_type(8))) int16_t int16x8_t;
typedef __attribute__((neon_vector_type(4))) int32_t int32x4_t;
typedef __attribute__((neon_vector_type(8))) uint8_t uint8x8_t;
typedef __attribute__((neon_vector_type(16))) uint8_t uint8x16_t;
typedef __attribute__((neon_vector_type(2))) float32_t float32x2_t;
typedef struct int32x4x2_t
{
  int32x4_t val[2];
} int32x4x2_t;
typedef struct uint16x4x3_t
{
  uint16x4_t val[3];
} uint16x4x3_t;
typedef struct uint8x16x4_t
{
  uint8x16_t val[4];
} uint8x16x4_t;
typedef struct float32x2x2_t
{
  float32x2_t val[2];
} float32x2x2_t;
typedef struct int16x8x3_t
{
  int16x8_t val[3];
} int16x8x3_t;
typedef struct int64x1x2_t
{
  int64x1_t val[2];
} int64x1x2_t;
typedef struct uint8x8x4_t
{
  uint8x8_t val[4];
} uint8x8x4_t;

int main(void)
{
  // vld2q_s32: lane k of vector j is element 2 * k + j; the pointer is
  // evaluated once
  int32_t a[8] = {0, 1, 2, 3, 4, 5, 6, 7};
  const int32_t *p = a;
  int32x4x2_t r;
  __builtin_neon_vld2q_v(&r, p++, 34);
  __CPROVER_assert(
    p == a + 1 && r.val[0][0] == 0 && r.val[0][3] == 6 && r.val[1][0] == 1 &&
      r.val[1][3] == 7,
    "vld2q_s32");

  // vld3_u16: 64-bit vectors
  uint16_t h[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
  uint16x4x3_t r3;
  __builtin_neon_vld3_v(&r3, h, 17);
  __CPROVER_assert(
    r3.val[2][0] == 2 && r3.val[2][3] == 11 && r3.val[0][1] == 3, "vld3_u16");

  // vld4q_u8
  uint8_t b[64];
  for(int i = 0; i < 64; ++i)
    b[i] = (uint8_t)i;
  uint8x16x4_t r4;
  __builtin_neon_vld4q_v(&r4, b, 48);
  __CPROVER_assert(
    r4.val[3][15] == 63 && r4.val[1][2] == 9 && r4.val[0][1] == 4, "vld4q_u8");

  // vld2_dup_f32: element j in all lanes of vector j
  float32_t f[2] = {1.5f, -2.0f};
  float32x2x2_t d2;
  __builtin_neon_vld2_dup_v(&d2, f, 9);
  __CPROVER_assert(
    d2.val[0][1] == 1.5f && d2.val[1][0] == -2.0f && d2.val[1][1] == -2.0f,
    "vld2_dup_f32");

  // vld3q_lane_s16: lane 7 of vector j is element j, the other lanes are
  // unchanged
  int16_t s[3] = {-1, -2, -3};
  int16x8x3_t src = {
    {{10, 10, 10, 10, 10, 10, 10, 10},
     {20, 20, 20, 20, 20, 20, 20, 20},
     {30, 30, 30, 30, 30, 30, 30, 30}}};
  int16x8x3_t l3;
  __builtin_neon_vld3q_lane_v(
    &l3,
    s,
    __builtin_bit_cast(int8x16_t, src.val[0]),
    __builtin_bit_cast(int8x16_t, src.val[1]),
    __builtin_bit_cast(int8x16_t, src.val[2]),
    7,
    33);
  __CPROVER_assert(
    l3.val[0][7] == -1 && l3.val[2][7] == -3 && l3.val[1][6] == 20 &&
      l3.val[2][0] == 30,
    "vld3q_lane_s16");

  // vst2q_s32: interleave the lanes again
  int32_t o[8];
  __builtin_neon_vst2q_v(
    o,
    __builtin_bit_cast(int8x16_t, r.val[0]),
    __builtin_bit_cast(int8x16_t, r.val[1]),
    34);
  __CPROVER_assert(o[1] == 1 && o[6] == 6 && o[7] == 7, "vst2q_s32");

  // vst3q_lane_s16: lane 7 of vector j to element j
  int16_t o3[3];
  __builtin_neon_vst3q_lane_v(
    o3,
    __builtin_bit_cast(int8x16_t, l3.val[0]),
    __builtin_bit_cast(int8x16_t, l3.val[1]),
    __builtin_bit_cast(int8x16_t, l3.val[2]),
    7,
    33);
  __CPROVER_assert(o3[0] == -1 && o3[1] == -2 && o3[2] == -3, "vst3q_lane_s16");

  // vld2_s64: vectors of one lane
  int64_t w[2] = {-5, 6};
  int64x1x2_t r64;
  __builtin_neon_vld2_v(&r64, w, 3);
  __CPROVER_assert(r64.val[0][0] == -5 && r64.val[1][0] == 6, "vld2_s64");

  // vst4_lane_u8: lane 5 of four 64-bit vectors
  uint8x8x4_t v4 = {
    {{1, 1, 1, 1, 1, 1, 1, 1},
     {2, 2, 2, 2, 2, 2, 2, 2},
     {3, 3, 3, 3, 3, 33, 3, 3},
     {4, 4, 4, 4, 4, 4, 4, 4}}};
  uint8_t o4[4];
  __builtin_neon_vst4_lane_v(
    o4,
    __builtin_bit_cast(int8x8_t, v4.val[0]),
    __builtin_bit_cast(int8x8_t, v4.val[1]),
    __builtin_bit_cast(int8x8_t, v4.val[2]),
    __builtin_bit_cast(int8x8_t, v4.val[3]),
    5,
    16);
  __CPROVER_assert(o4[0] == 1 && o4[2] == 33 && o4[3] == 4, "vst4_lane_u8");

  return 0;
}
