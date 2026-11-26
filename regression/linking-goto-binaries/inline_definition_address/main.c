#include "list.h"

#include <assert.h>

// This file holds the external definition of list_tag (C11 6.7.4p7).
extern inline int list_tag(list_t l);

struct impl
{
  struct impl_base base;
  int x;
};

int main(void)
{
  // list_tag has external linkage: it is one function, with one address
  // (C11 6.2.2p2, 6.5.9p6), whichever definition a call uses (6.7.4p7).
  assert(addr_other() == &list_tag);
  assert(table_other() == &list_tag);

  list_t l = create_other();
  assert(call_other(l) == 42);
  assert(call_via_pointer_other(l) == 42);
  assert(addr_other()(l) == 42);

  struct impl object = {{1}, 2};
  assert(addr_other()(&object) == 1);
  assert(addr_other() != &list_tag); // fails
  return 0;
}
