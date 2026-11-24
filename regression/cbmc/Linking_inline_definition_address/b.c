#include "list.h"

// struct impl differs from a.c's
struct impl
{
  struct impl_base base;
  long y;
};

static struct impl object = {{42}, 0};

// the function designator is converted to the address of the function
static const fn_t table[] = {list_tag};

fn_t addr_b(void)
{
  return &list_tag;
}

fn_t table_b(void)
{
  return table[0];
}

int call_b(list_t l)
{
  return list_tag(l);
}

int call_via_pointer_b(list_t l)
{
  fn_t f = list_tag;
  return f(l);
}

list_t create_b(void)
{
  return &object;
}
