#include <assert.h>

int nondet_int(void);

int main(void)
{
  int x = 0;

  while(1)
    // clang-format off
    __CPROVER_assigns(x)
    __CPROVER_loop_invariant(0 <= x && x <= 10)
    // clang-format on
    {
      if(nondet_int())
      {
        if(x < 10)
          x++;
      }
      else
      {
        // never left, but it has no jump that leaves it
        do
          // clang-format off
          __CPROVER_assigns(x)
          __CPROVER_loop_invariant(0 <= x && x <= 10)
          // clang-format on
          {
            assert(x <= 10);
            if(x > 0)
              x--;
          }
        while(1);
      }
    }
  return 0;
}
