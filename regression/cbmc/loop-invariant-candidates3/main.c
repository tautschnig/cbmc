#include <assert.h>

int main()
{
  unsigned n;
  __CPROVER_assume(n <= 100);
  unsigned i = 0, sum = 0;
  while(i < n)
  {
    sum += 2;
    i++;
  }
  // sum == 2 * i is not among the candidates: the loop's invariants (i <=
  // n, sum >= i) do not prove it
  assert(sum == 2 * n);
  assert(i == n);
  return 0;
}
