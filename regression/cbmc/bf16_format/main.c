#include <assert.h>

// __bf16 is bfloat16 (8 exponent bits, 7 fraction bits), a type that GCC 13
// and later and Clang 15 and later support.
#if(defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13) ||             \
  (defined(__clang__) && __clang_major__ >= 15)
#  define HAVE_BF16
#endif

#ifdef HAVE_BF16
__bf16 add(__bf16 x, __bf16 y)
{
  return x + y;
}
#endif

int main(void)
{
#ifdef HAVE_BF16
  // the range is that of float
  __bf16 big = 100000.0f; // binary16 overflows above 65504
  assert((float)big == 99840.0f);
  __bf16 small = 1e-10f; // below the binary16 range
  assert((float)small != 0.0f);
  __bf16 subnormal = 0x1p-133f;
  assert((float)subnormal == 0x1p-133f);

  // 8 significant bits
  __bf16 r = 257.0f;
  assert((float)r == 256.0f);
  int i = 257;
  __bf16 k = i;
  assert((float)k == 256.0f);

  // conversions round once
  double d = 1.0 + 0x1p-8 + 0x1p-30;
  __bf16 h = d;
  assert((float)h == 0x1.02p+0f);
  assert((long)(__bf16)3.0e9f == 3003121664L);

  // arithmetic
  __bf16 c = add(1.0f, 0x1p-8f); // ties to even
  assert((float)c == 1.0f);
  __bf16 q = (__bf16)1.0f / (__bf16)3.0f;
  assert((float)q == 0x1.56p-2f);
  assert(sizeof(big) == 2);

#  ifndef __clang__
  // GCC's bf16 suffix
  assert(sizeof(1.5bf16) == 2);
  __bf16 t = 1.00390625bf16; // 1 + 2^-8 rounds to even
  assert((float)t == 1.0f);
#  endif
#endif
  return 0;
}
