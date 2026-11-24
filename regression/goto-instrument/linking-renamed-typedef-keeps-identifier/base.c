#include "common.h"

int base_get(void)
{
  struct X x = {1};
  struct Y y = {&x};
  return y.x->a;
}
