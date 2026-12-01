#include <assert.h>

// This file is linked first; supp.c, linked second, has a declaration or a
// definition of each of these functions, as the function names say.
__attribute__((weak)) int weak_declaration(void)
{
  return 1;
}
__attribute__((weak)) int weak_weak(void)
{
  return 1;
}
__attribute__((weak)) int weak_weak_other_type(int x)
{
  return x;
}
__attribute__((weak)) int weak_strong(void)
{
  return 1;
}
int strong_weak(void)
{
  return 1;
}
int declaration_weak(void);

int call_weak_declaration(void);

int main(void)
{
  assert(call_weak_declaration() == 1);
  assert(weak_weak() == 1);
  assert(weak_weak_other_type(1) == 1);
  assert(weak_strong() == 2);
  assert(strong_weak() == 1);
  assert(declaration_weak() == 2);
  return 0;
}
