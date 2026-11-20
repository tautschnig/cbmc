#include <stdlib.h>

extern unsigned long long __CPROVER_cost_steps;

static int cmp(const void *a, const void *b)
{
  return 0;
}

int main()
{
  // n * bit_width(n) does not fit into 64 bits
  qsort(NULL, ~(size_t)0, 0, cmp);
  __CPROVER_assert(__CPROVER_cost_steps == ~0ull, "saturated");
  qsort(NULL, ~(size_t)0, 0, cmp);
  __CPROVER_assert(__CPROVER_cost_steps == ~0ull, "still saturated");
  return 0;
}
