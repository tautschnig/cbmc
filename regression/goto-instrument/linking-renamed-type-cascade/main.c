#define SECOND_X
#include "common.h"

#include <assert.h>

int base_get(void);
int get_b1(struct Y6 *);
int get_b2(struct Y6 *);
int get_b3(struct Y6 *);

int main(void)
{
  struct X x = {1, 2};
  struct Y1 y1 = {&x};
  struct Y2 y2 = {&y1};
  struct Y3 y3 = {&y2};
  struct Y4 y4 = {&y3};
  struct Y5 y5 = {&y4};
  struct Y6 y6 = {&y5};
  assert(base_get() == 1);
  assert(get_b1(&y6) == 2);
  assert(get_b2(&y6) == 2);
  assert(get_b3(&y6) == 2);
  return 0;
}
