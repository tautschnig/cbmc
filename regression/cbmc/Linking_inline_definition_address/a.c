#include "list.h"

struct impl
{
  struct impl_base base;
  int x;
};

fn_t addr_a(void)
{
  return &list_tag;
}
