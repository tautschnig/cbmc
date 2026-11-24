// GCC's AArch64 built-in types and builtins use bfloat16 (8 exponent bits, 7
// fraction bits) for __bf16, as GCC 16's arm_private_neon_types.h, arm_bf16.h
// and arm_neon.h use them, and IEEE binary16 for __fp16.
#pragma GCC aarch64 "arm_neon.h"
typedef __Bfloat16x4_t bfloat16x4_t;
typedef __Bfloat16x8_t bfloat16x8_t;
typedef __builtin_aarch64_simd_bf bfloat16_t;
typedef __builtin_aarch64_simd_hf float16_t;

_Static_assert(
  !__builtin_types_compatible_p(bfloat16_t, float16_t),
  "bfloat16 is not binary16");

// vcvth_bf16_f32 and vcvtah_f32_bf16
_Static_assert(
  __builtin_types_compatible_p(
    __typeof__(__builtin_aarch64_bfcvtbf(1.0f)),
    bfloat16_t),
  "bfcvt returns bfloat16");
_Static_assert(sizeof(__builtin_aarch64_bfcvtsf(0)) == 4, "declared");
_Static_assert(
  __builtin_types_compatible_p(
    __typeof__(__builtin_aarch64_bfcvtsf),
    float(bfloat16_t)),
  "bfcvtsf takes bfloat16");

// vld1q_bf16, declared on demand
_Static_assert(sizeof(__builtin_aarch64_ld1v8bf(0)) == 16, "declared");
_Static_assert(
  __builtin_types_compatible_p(
    __typeof__(__builtin_aarch64_ld1v8bf),
    bfloat16x8_t(const bfloat16_t *)),
  "ld1v8bf loads bfloat16");

// vld1_bf16_x2, declared by the pragma
_Static_assert(
  __builtin_types_compatible_p(
    __typeof__(__builtin_aarch64_ld1x2v4bf),
    bfloat16x4x2_t(const bfloat16_t *)),
  "ld1x2v4bf loads bfloat16");

int main()
{
  bfloat16x4_t v = {100000.0f, 257.0f, 1.0f, 0x1p-133f};
  __CPROVER_assert((float)v[0] == 99840.0f, "the range is that of float");
  __CPROVER_assert((float)v[1] == 256.0f, "8 significant bits");
  __CPROVER_assert((float)v[3] == 0x1p-133f, "subnormal");
  float16_t h = 100000.0f;
  __CPROVER_assert((float)h > 65504.0f, "binary16 overflows");
  return 0;
}
