#include <cassert>

int main()
{
#if(defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13) ||             \
  (defined(__clang__) && __clang_major__ >= 15)
  // __bf16 is bfloat16: the range is that of float, with 8 significant bits
  __bf16 big = 100000.0f;
  assert((float)big == 99840.0f);
  __bf16 r = 257.0f;
  assert((float)r == 256.0f);
  assert(sizeof(big) == 2);
#endif
  return 0;
}
