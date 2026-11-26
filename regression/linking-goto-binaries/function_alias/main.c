#include <assert.h>

// defined in other.c
int alias_function(int);
extern int alias_object;

int main(void)
{
  assert(alias_function(1) == 2);
  assert(alias_object == 42);
  return 0;
}
