#include <assert.h>

int nondet_int(void);

int main(void)
{
  int n = nondet_int();
  __CPROVER_assume(n >= 1 && n <= 4);
  int m[3][n];

  // The elements of m are variable length arrays, of size n * sizeof(int),
  // which is not a constant.
  int(*p)[n] = m;
  p++;
  assert((char *)p - (char *)m == n * sizeof(int));
  assert((char *)p - (char *)m == sizeof(int));
  assert((p + 2) - p == 2);
  assert((p + 2) - p == 2 * n);

  return 0;
}
