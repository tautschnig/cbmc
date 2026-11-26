#include <assert.h>

int nondet_int(void);

int main(void)
{
  int n = nondet_int();
  __CPROVER_assume(n >= 2 && n <= 4);
  // an array of variable-length arrays, of which symex keeps each element
  // as an object of its own
  int m[3][n];

  // indices that are not constant
  int i = nondet_int(), j = nondet_int(), k = nondet_int();
  __CPROVER_assume(i >= 0 && i < 3 && j >= 0 && j < 3 && k >= 0 && k < n);
  m[i][1] = 5;
  m[j][0] = 7;
  m[j][k] = 9;
  assert(i == j || m[i][1] == 5);
  assert(m[j][k] == 9);
  assert(k == 0 || m[j][0] == 7);
  assert(m[i][1] == 5 || (i == j && k == 1));

  // a pointer whose value constant propagation knows
  int *p = &m[0][0];
  *p = 11;
  assert(m[0][0] == 11);
  assert(*p == 11);

  assert(m[i][1] == 5); // fails if i == j and k == 1
  return 0;
}
