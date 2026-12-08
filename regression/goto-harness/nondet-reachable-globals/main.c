#include <assert.h>

int used_directly;
int used_in_callee;
int used_through_function_pointer;

void callee(void)
{
  assert(used_in_callee == 0);
}

void called_through_function_pointer(void)
{
  assert(used_through_function_pointer == 0);
}

void entry_function(void)
{
  void (*fp)(void) = called_through_function_pointer;
  assert(used_directly == 0);
  callee();
  fp();
}
