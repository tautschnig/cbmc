#include <assert.h>

#define ABS(x) _Generic((x), int: __builtin_abs, long: __builtin_labs)(x)

int main(void)
{
  int i = -1;
  long l = -2;
  assert(ABS(i) == 1);
  assert(ABS(l) == 2l);

  // parentheses, nesting and a default association
  assert((_Generic(l, default: _Generic(i, int: __builtin_abs)))(i) == 1);

  // type-generic built-ins
  int r;
  assert(!_Generic(i, int: __builtin_add_overflow)(i, 2, &r));
  assert(r == 1);
  assert(_Generic(&i, int *: __atomic_load_n)(&i, __ATOMIC_SEQ_CST) == -1);

  return 0;
}
