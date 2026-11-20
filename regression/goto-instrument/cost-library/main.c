#include <stdlib.h>
#include <string.h>

#ifndef __GNUC__
size_t __builtin_strlen(const char *);
int __builtin_memcmp(const void *, const void *, size_t);
#endif

extern unsigned long long __CPROVER_cost_steps;
extern unsigned long long __CPROVER_cost_unknown_calls;

static int cmp(const void *a, const void *b)
{
  return *(const int *)a - *(const int *)b;
}

int main()
{
  char buf[16];
  int arr[8] = {0};
  unsigned long long before;

  // O(n) in reality, O(1) array intrinsics in the models
  before = __CPROVER_cost_steps;
  memcpy(buf, "0123456789", 10);
  __CPROVER_assert(__CPROVER_cost_steps - before == 10, "memcpy");

  before = __CPROVER_cost_steps;
  memmove(buf + 1, buf, 9);
  __CPROVER_assert(__CPROVER_cost_steps - before == 9, "memmove");

  before = __CPROVER_cost_steps;
  memset(buf, 'a', 15);
  __CPROVER_assert(__CPROVER_cost_steps - before == 15, "memset");
  buf[15] = 0;

  // no model: n * bit_width(n) comparisons, bit_width(n) for bsearch
  before = __CPROVER_cost_steps;
  qsort(arr, 8, sizeof(int), cmp);
  __CPROVER_assert(__CPROVER_cost_steps - before == 8 * 4, "qsort");

  before = __CPROVER_cost_steps;
  int key = 0;
  bsearch(&key, arr, 8, sizeof(int), cmp);
  __CPROVER_assert(__CPROVER_cost_steps - before == 4, "bsearch");

  // no model: length plus one, or n
  before = __CPROVER_cost_steps;
  __builtin_strlen(buf);
  __CPROVER_assert(__CPROVER_cost_steps - before == 16, "__builtin_strlen");

  before = __CPROVER_cost_steps;
  __builtin_memcmp(buf, buf + 1, 6);
  __CPROVER_assert(__CPROVER_cost_steps - before == 6, "__builtin_memcmp");

  // naive O(n*m) model, charged as O(n+m)
  before = __CPROVER_cost_steps;
  strstr("abababababc", "abc");
  __CPROVER_assert(__CPROVER_cost_steps - before == 12 + 4, "strstr");

  // the zeroing done by calloc is linear in the size
  before = __CPROVER_cost_steps;
  char *p = calloc(4, 8);
  __CPROVER_assert(__CPROVER_cost_steps - before == 1 + 32, "calloc");

  // realloc copies the old object; malloc and free are entered once each
  before = __CPROVER_cost_steps;
  p = realloc(p, 64);
  __CPROVER_assert(__CPROVER_cost_steps - before == 32 + 2, "realloc");
  free(p);

  // summarised functions are not of unknown cost
  __CPROVER_assert(__CPROVER_cost_unknown_calls == 0, "no unknown calls");

  return 0;
}
