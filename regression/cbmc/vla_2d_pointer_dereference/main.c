#include <assert.h>

int nondet_int(void);

int main(void)
{
  int n = nondet_int();
  __CPROVER_assume(n >= 2 && n <= 4);
  int m[3][n];
  m[2][0] = 20;
  m[1][n - 1] = 10;

  // pointers into rows other than the first one: the offset of the object
  // pointed to depends on n
  int *r = &m[2][0];
  assert(*r == 20);
  *r = 39;
  assert(m[2][0] == 39);

  int *s = &m[1][n - 1];
  assert(*s == 10);
  assert(*(s + 1) == 39); // the first element of the next row
  *(s + 1) = 43;
  assert(m[2][0] == 43);
  assert(m[1][n - 1] == 10);

  // a byte of an element
  unsigned char *c = (unsigned char *)&m[0][0];
  c[4 * n] = 0x11;
  assert(*(unsigned char *)&m[1][0] == 0x11);

  assert(*r == 39); // fails: m[2][0] is 43
  return 0;
}
