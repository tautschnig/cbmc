#include <cassert>

// Declared without a body in both translation units, as glibc's <stdio.h>
// declares struct _IO_marker. The C and the C++ front-end represent such a
// type differently.
struct S;

struct S *cpp_object;

extern "C" int c_is_null(void);

int main()
{
  assert(cpp_object == 0);
  assert(c_is_null());
  return 0;
}
