#include <assert.h>

int main()
{
#if defined(__GNUC__) && !defined(__clang__)
  // accepted by GCC, but not Clang
  assert(0 < 50.0d);

  assert(0 < 1.0w);
  assert(0 < 1.0q);
  assert(0 < 1.0W);
  assert(0 < 1.0Q);

  // decimal floating-point constants, which CBMC cannot compare
  assert(sizeof(1.0df) == 4);
  assert(sizeof(1.0dd) == 8);
  assert(sizeof(1.0dl) == 16);

#endif

  return 0;
}
