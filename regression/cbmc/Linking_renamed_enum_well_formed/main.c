#include <assert.h>

// enum E differs from the one of module.c
enum E
{
  E_B = 2,
  E_C = 3
};

int module_get(void);

int main(void)
{
  enum E e = E_C;
  assert(module_get() == 1);
  assert(e == 3);
  return 0;
}
