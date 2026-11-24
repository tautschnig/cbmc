#include "list.h"

#include <assert.h>

// struct impl is incomplete in this file, which holds the external
// definition of list_tag (C11 6.7.4p7).
extern inline int list_tag(list_t l);

int main(void)
{
  // list_tag has external linkage: it is one function, with one address
  // (C11 6.2.2p2, 6.5.9p6), whichever definition a call uses (6.7.4p7).
  assert(addr_a() == &list_tag);
  assert(addr_b() == &list_tag);
  assert(table_b() == &list_tag);

  list_t l = create_b();
  assert(call_b(l) == 42);
  assert(call_via_pointer_b(l) == 42);
  assert(addr_b()(l) == 42);
#ifndef NATIVE
  assert(addr_b() != addr_a()); // fails
#endif
  return 0;
}
