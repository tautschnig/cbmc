#include <stdlib.h>

struct pool
{
  int count;
  int started;
};

int nondet_int(void);

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  p->count = 0;
  p->started = 0;
  int n = nondet_int();
  __CPROVER_assume(0 <= n && n <= 100);
  // (as a pool's loop that starts its threads and counts them)
  for(int i = 0; i < n; i++)
  {
    p->count++;
    p->started++;
  }
  __CPROVER_assert(p->count == n, "count is n");
  return 0;
}
