#include "common.h"

int base_get(void)
{
  struct X x = {1};
  struct Y1 y1 = {&x};
  struct Y2 y2 = {&y1};
  struct Y3 y3 = {&y2};
  struct Y4 y4 = {&y3};
  struct Y5 y5 = {&y4};
  struct Y6 y6 = {&y5};
  struct Y6 *p = &y6;
  return p->y->y->y->y->y->x->a;
}
