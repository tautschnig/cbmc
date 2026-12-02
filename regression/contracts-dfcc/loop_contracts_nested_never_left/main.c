#include <assert.h>

int nondet_int(void);

int main(void)
{
  int x = 0;

  if(nondet_int())
  {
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
          // never left: the jump that leaves it has condition false
          while(1)
            // clang-format off
            __CPROVER_assigns(x)
            __CPROVER_loop_invariant(0 <= x && x <= 10)
            // clang-format on
            {
              assert(x <= 10);
              if(x > 0)
                x--;
            }
        }
      }
  }
  else
  {
    for(;;)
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
          // never left either
          for(;;)
            // clang-format off
            __CPROVER_assigns(x)
            __CPROVER_loop_invariant(0 <= x && x <= 10)
            // clang-format on
            {
              assert(x <= 10);
              if(x > 0)
                x--;
            }
        }
      }
  }
  return 0;
}
