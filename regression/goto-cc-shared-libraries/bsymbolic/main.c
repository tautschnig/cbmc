#include <assert.h>

int lib_entry(void);

int helper(void)
{
  return 2;
}

int main(void)
{
  assert(lib_entry() == 1);
  return 0;
}
