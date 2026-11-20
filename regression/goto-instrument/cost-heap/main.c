#include <stdlib.h>

extern unsigned long long __CPROVER_cost_allocated_bytes;
extern unsigned long long __CPROVER_cost_live_bytes;
extern unsigned long long __CPROVER_cost_peak_live_bytes;

int main()
{
  // allocate and free in a loop: live bytes stay bounded
  for(int i = 0; i < 3; ++i)
  {
    char *p = malloc(10);
    free(p);
  }
  __CPROVER_assert(__CPROVER_cost_allocated_bytes == 30, "allocated in loop");
  __CPROVER_assert(__CPROVER_cost_live_bytes == 0, "live after loop");
  __CPROVER_assert(__CPROVER_cost_peak_live_bytes == 10, "peak after loop");

  // free(NULL) does not change the counters
  free(NULL);
  __CPROVER_assert(__CPROVER_cost_live_bytes == 0, "free(NULL)");

  // keep two objects alive
  int *a = calloc(2, sizeof(int));
  char *b = malloc(5);
  __CPROVER_assert(
    __CPROVER_cost_live_bytes == 2 * sizeof(int) + 5, "two objects live");

  // realloc allocates the new object before releasing the old one
  b = realloc(b, 20);
  __CPROVER_assert(
    __CPROVER_cost_allocated_bytes == 30 + 2 * sizeof(int) + 5 + 20,
    "allocated after realloc");
  __CPROVER_assert(
    __CPROVER_cost_live_bytes == 2 * sizeof(int) + 20, "live after realloc");
  __CPROVER_assert(
    __CPROVER_cost_peak_live_bytes == 2 * sizeof(int) + 25,
    "peak after realloc");

  free(a);
  free(b);
  __CPROVER_assert(__CPROVER_cost_live_bytes == 0, "all freed");

  // memory allocated with __CPROVER_allocate directly is counted as well
  void *c = __CPROVER_allocate(7, 0);
  __CPROVER_assert(__CPROVER_cost_live_bytes == 7, "__CPROVER_allocate");

  return 0;
}
