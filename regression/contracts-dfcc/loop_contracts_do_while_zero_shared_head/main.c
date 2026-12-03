#include <assert.h>

int nondet_int(void);

int main(void)
{
  int x = 0;
  int n = nondet_int();
  __CPROVER_assume(0 <= n && n <= 1000);

  for(int k = 0; k < n; ++k)
    // clang-format off
    __CPROVER_assigns(k, x)
    __CPROVER_loop_invariant(0 <= k && k <= n && x == k)
    // clang-format on
    {
      // fake loops that share their head (as macros expand to them)
      do
      {
        do
        {
          x++;
        } while(0);
        x--;
      } while(0);
      x++;
    }

  assert(x == n);
  return 0;
}
