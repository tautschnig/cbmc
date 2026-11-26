#include <stdlib.h>

struct S
{
  int a;
  int b;
};

void set(int *x)
{
  *x = 1;
}

int main()
{
  struct S *p = malloc(sizeof(struct S));
  if(!p)
    return 0;
  p->a = 0;
  for(int i = 0; i < 3; i++)
    // clang-format off
    __CPROVER_loop_invariant(0 <= i && i <= 3)
    // clang-format on
    {
      set(&p->b);
    }
  __CPROVER_assert(p->a == 0, "a unchanged");
  return 0;
}
