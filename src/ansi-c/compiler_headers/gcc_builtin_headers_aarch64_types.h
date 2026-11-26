// clang-format off
// Types that GCC's AArch64 back end provides (aarch64-builtins.cc) and that
// its arm_neon.h, arm_acle.h, arm_fp16.h and arm_bf16.h use. Sizes, alignments
// and element types as reported by GCC 12 to 16.
typedef unsigned char __Poly8_t;
typedef unsigned short __Poly16_t;
typedef unsigned long __Poly64_t;
typedef unsigned __int128 __Poly128_t;
typedef signed char __builtin_aarch64_simd_qi;
typedef short __builtin_aarch64_simd_hi;
typedef int __builtin_aarch64_simd_si;
typedef long __builtin_aarch64_simd_di;
typedef float __builtin_aarch64_simd_sf;
typedef double __builtin_aarch64_simd_df;
// __fp16 is IEEE binary16, __bf16 is bfloat16 (__CPROVER_BFloat16, as
// __bf16 is a keyword only for some compiler versions).
typedef __CPROVER_Float16 __builtin_aarch64_simd_hf;
typedef __CPROVER_BFloat16 __builtin_aarch64_simd_bf;
typedef signed char __Int8x8_t __attribute__((__vector_size__(8)));
typedef short __Int16x4_t __attribute__((__vector_size__(8)));
typedef int __Int32x2_t __attribute__((__vector_size__(8)));
typedef long __Int64x1_t __attribute__((__vector_size__(8)));
typedef unsigned char __Uint8x8_t __attribute__((__vector_size__(8)));
typedef unsigned short __Uint16x4_t __attribute__((__vector_size__(8)));
typedef unsigned int __Uint32x2_t __attribute__((__vector_size__(8)));
typedef unsigned long __Uint64x1_t __attribute__((__vector_size__(8)));
typedef __CPROVER_Float16 __Float16x4_t __attribute__((__vector_size__(8)));
typedef float __Float32x2_t __attribute__((__vector_size__(8)));
typedef double __Float64x1_t __attribute__((__vector_size__(8)));
typedef __Poly8_t __Poly8x8_t __attribute__((__vector_size__(8)));
typedef __Poly16_t __Poly16x4_t __attribute__((__vector_size__(8)));
typedef __Poly64_t __Poly64x1_t __attribute__((__vector_size__(8)));
typedef __CPROVER_BFloat16 __Bfloat16x4_t __attribute__((__vector_size__(8)));
typedef __mfp8 __Mfloat8x8_t __attribute__((__vector_size__(8)));
typedef signed char __Int8x16_t __attribute__((__vector_size__(16)));
typedef short __Int16x8_t __attribute__((__vector_size__(16)));
typedef int __Int32x4_t __attribute__((__vector_size__(16)));
typedef long __Int64x2_t __attribute__((__vector_size__(16)));
typedef unsigned char __Uint8x16_t __attribute__((__vector_size__(16)));
typedef unsigned short __Uint16x8_t __attribute__((__vector_size__(16)));
typedef unsigned int __Uint32x4_t __attribute__((__vector_size__(16)));
typedef unsigned long __Uint64x2_t __attribute__((__vector_size__(16)));
typedef __CPROVER_Float16 __Float16x8_t __attribute__((__vector_size__(16)));
// __Float32x4_t and __Float64x2_t are in gcc_builtin_headers_types.h
typedef __Poly8_t __Poly8x16_t __attribute__((__vector_size__(16)));
typedef __Poly16_t __Poly16x8_t __attribute__((__vector_size__(16)));
typedef __Poly64_t __Poly64x2_t __attribute__((__vector_size__(16)));
typedef __CPROVER_BFloat16 __Bfloat16x8_t __attribute__((__vector_size__(16)));
typedef __mfp8 __Mfloat8x16_t __attribute__((__vector_size__(16)));
// LS64 data (GCC 12 and later)
typedef struct __arm_data512_t { unsigned long val[8]; } __arm_data512_t;
// clang-format on
