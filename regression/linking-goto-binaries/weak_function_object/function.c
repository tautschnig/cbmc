#include <assert.h>

#ifdef __GNUC__
// a weak definition, which a definition of an object overrides
__attribute__((weak)) void foo(void)
{
}
#else
void foo(void);
#endif

// only declared
void bar(void);

int *foo_object_address(void);
int *bar_object_address(void);

void (*foo_pointer)(void) = foo;

int main(void)
{
  // The objects override the functions of the same names: the addresses of
  // the functions are those of the objects.
  assert((void *)foo == (void *)foo_object_address());
  assert((void *)foo_pointer == (void *)foo_object_address());
  assert((void *)&bar == (void *)bar_object_address());
  assert(*foo_object_address() == 42);
  assert(*bar_object_address() == 0);

  int nondet;
  if(nondet)
  {
    // Natively, this executes the bytes of the object foo.
    foo();
    assert(0);
  }

  return 0;
}
