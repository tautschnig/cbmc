#include <assert.h>

int *foo_object_address(void);
int *bar_object_address(void);
void *foo_function_address(void);
void *bar_function_address(void);
void call_foo(void);

int main(void)
{
  // The objects override the functions of the same names: the addresses of
  // the functions are those of the objects.
  assert(foo_function_address() == (void *)foo_object_address());
  assert(bar_function_address() == (void *)bar_object_address());
  assert(*foo_object_address() == 42);
  assert(*bar_object_address() == 0);

  int nondet;
  if(nondet)
  {
    // Natively, this executes the bytes of the object foo.
    call_foo();
    assert(0);
  }

  return 0;
}
