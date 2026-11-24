#include <assert.h>

int nondet_int(void);

int main(void)
{
  int n = nondet_int();
  __CPROVER_assume(n >= 1 && n <= 4);

  // The elements of m are variable length arrays, of size n * sizeof(int),
  // which is not a constant.
  int m[3][n];
  int(*p)[n] = m;
  int(*q)[n] = p + 2;
  assert((char *)q == (char *)m + 2 * n * sizeof(int));
  assert(q == &m[2]);
  p++;
  assert(p == &m[1]);
  p += 1;
  assert(p == q);
  p = p - 2;
  assert(p == m);
  p -= -1;
  assert(p == &m[1]);
  assert((p + 1) - p == 1);
  assert(p - (p + 1) == -1);
  assert((m + 2) - m == 2);
  assert(&(*(p + 1))[n - 1] == &m[2][n - 1]);

  // access an array through such a pointer
  int a[n];
  int(*r)[n] = &a + 1;
  (*(r - 1))[n - 1] = 42;
  assert(a[n - 1] == 42);
  a[0] = 41;
  assert(r[-1][0] == 41);

  return 0;
}
