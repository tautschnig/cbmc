// Element-wise minimum and maximum with __builtin_neon_* builtins as Clang
// 21's <arm_neon.h> makes them (little-endian), with the types of Clang's
// <arm_vector_types.h>. The values are those that clang 21 computes for the
// intrinsics named in the comments on AArch64 (with non-constant operands:
// for constant operands, LLVM may choose another of two NaN operands).
typedef signed char int8_t;
typedef short int16_t;
typedef unsigned char uint8_t;
typedef unsigned int uint32_t;
typedef float float32_t;
typedef double float64_t;
typedef _Float16 float16_t;

typedef __attribute__((neon_vector_type(8))) int8_t int8x8_t;
typedef __attribute__((neon_vector_type(16))) int8_t int8x16_t;
typedef __attribute__((neon_vector_type(16))) uint8_t uint8x16_t;
typedef __attribute__((neon_vector_type(4))) int16_t int16x4_t;
typedef __attribute__((neon_vector_type(4))) uint32_t uint32x4_t;
typedef __attribute__((neon_vector_type(4))) float32_t float32x4_t;
typedef __attribute__((neon_vector_type(1))) float64_t float64x1_t;
typedef __attribute__((neon_vector_type(8))) float16_t float16x8_t;

int main(void)
{
  // vminq_s8, vmaxq_s8, vminq_u8, vmaxq_u8: 0x80 is -128 or 128
  int8x16_t a = {-128, -128, -128, -128};
  int8x16_t b = {1, 1, 1, 1};
  int8x16_t s_min = __builtin_neon_vminq_v(a, b, 32);
  int8x16_t s_max = __builtin_neon_vmaxq_v(a, b, 32);
  uint8x16_t u_min =
    __builtin_bit_cast(uint8x16_t, __builtin_neon_vminq_v(a, b, 48));
  uint8x16_t u_max =
    __builtin_bit_cast(uint8x16_t, __builtin_neon_vmaxq_v(a, b, 48));
  __CPROVER_assert(
    s_min[0] == -128 && s_max[3] == 1 && s_max[4] == 0, "vminq_s8, vmaxq_s8");
  __CPROVER_assert(
    u_min[0] == 1 && u_max[3] == 0x80 && u_min[4] == 0, "vminq_u8, vmaxq_u8");

  // vmin_s16
  int16x4_t h = {-5, 7, 0, -32768};
  int16x4_t h2 = {3, -9, 0, 32767};
  int16x4_t h_min = __builtin_bit_cast(
    int16x4_t,
    __builtin_neon_vmin_v(
      __builtin_bit_cast(int8x8_t, h), __builtin_bit_cast(int8x8_t, h2), 1));
  __CPROVER_assert(
    h_min[0] == -5 && h_min[1] == -9 && h_min[3] == -32768, "vmin_s16");

  // vminq_f32, vmaxq_f32: a quiet NaN, a signalling NaN (made quiet), -0
  // below +0, a signalling NaN before a quiet one
  uint32x4_t fa = {0x7fc00001, 0x3f800000, 0x80000000, 0x7fc00005};
  uint32x4_t fb = {0x3f800000, 0xff800002, 0x00000000, 0x7f800007};
  uint32x4_t f_min = __builtin_bit_cast(
    uint32x4_t,
    __builtin_neon_vminq_v(
      __builtin_bit_cast(int8x16_t, fa),
      __builtin_bit_cast(int8x16_t, fb),
      41));
  uint32x4_t f_max = __builtin_bit_cast(
    uint32x4_t,
    __builtin_neon_vmaxq_v(
      __builtin_bit_cast(int8x16_t, fa),
      __builtin_bit_cast(int8x16_t, fb),
      41));
  __CPROVER_assert(
    f_min[0] == 0x7fc00001 && f_max[0] == 0x7fc00001, "quiet NaN");
  __CPROVER_assert(
    f_min[1] == 0xffc00002 && f_max[1] == 0xffc00002, "signalling NaN");
  __CPROVER_assert(f_min[2] == 0x80000000 && f_max[2] == 0, "zeros");
  __CPROVER_assert(
    f_min[3] == 0x7fc00007 && f_max[3] == 0x7fc00007, "signalling first");

  // vmin_f64, vmax_f64
  float64x1_t d = {-2.5};
  float64x1_t d2 = {1.0};
  float64x1_t d_min = __builtin_bit_cast(
    float64x1_t,
    __builtin_neon_vmin_v(
      __builtin_bit_cast(int8x8_t, d), __builtin_bit_cast(int8x8_t, d2), 10));
  float64x1_t d_max = __builtin_bit_cast(
    float64x1_t,
    __builtin_neon_vmax_v(
      __builtin_bit_cast(int8x8_t, d), __builtin_bit_cast(int8x8_t, d2), 10));
  __CPROVER_assert(d_min[0] == -2.5 && d_max[0] == 1.0, "vmin_f64, vmax_f64");

  // vminq_f16, vmaxq_f16
  float16x8_t e = {
    -1.5f16, -1.5f16, -1.5f16, -1.5f16, -1.5f16, -1.5f16, -1.5f16, -1.5f16};
  float16x8_t e2 = {
    0.25f16, 0.25f16, 0.25f16, 0.25f16, 0.25f16, 0.25f16, 0.25f16, 0.25f16};
  float16x8_t e_min = __builtin_bit_cast(
    float16x8_t,
    __builtin_neon_vminq_f16(
      __builtin_bit_cast(int8x16_t, e), __builtin_bit_cast(int8x16_t, e2), 40));
  float16x8_t e_max = __builtin_bit_cast(
    float16x8_t,
    __builtin_neon_vmaxq_f16(
      __builtin_bit_cast(int8x16_t, e), __builtin_bit_cast(int8x16_t, e2), 40));
  __CPROVER_assert(
    e_min[7] == -1.5f16 && e_max[0] == 0.25f16, "vminq_f16, vmaxq_f16");

  return 0;
}
