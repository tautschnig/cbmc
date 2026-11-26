#define SECOND_X
#include "common.h"

#include <assert.h>

int base_get(void);
int get_b1(V_t *);
int get_b2(V_t *);

int main(void)
{
  struct X x = {1, 2};
  struct Y y = {&x};
  V_t v = {&y};
  assert(base_get() == 1);
  assert(get_b1(&v) == 2);
  assert(get_b2(&v) == 2);
  return 0;
}
