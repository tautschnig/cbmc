#include <assert.h>

int lib_get(void);

int main(void)
{
  assert(lib_get() == 1);
  return 0;
}
