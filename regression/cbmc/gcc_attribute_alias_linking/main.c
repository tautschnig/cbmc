#include <assert.h>

// defined in other.c, as aliases
int alias_function(int);
extern int alias_object;
int alias_of_static(int);

int (*function_pointer)(int) = alias_function;

int main(void)
{
  assert(alias_function(1) == 2);
  assert(function_pointer(2) == 3);
  assert(alias_object == 42);
  assert(alias_of_static(1) == 0);
  return 0;
}
