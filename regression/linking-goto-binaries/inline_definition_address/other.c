#include "list.h"

// struct impl differs from main.c's
struct impl
{
  struct impl_base base;
  long y;
};

static struct impl object = {{42}, 0};

// the function designator is converted to the address of the function
static const fn_t table[] = {list_tag};

fn_t addr_other(void)
{
  return &list_tag;
}

fn_t table_other(void)
{
  return table[0];
}

int call_other(list_t l)
{
  return list_tag(l);
}

int call_via_pointer_other(list_t l)
{
  fn_t f = list_tag;
  return f(l);
}

list_t create_other(void)
{
  return &object;
}
