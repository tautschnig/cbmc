#include <stdlib.h>

int main(void)
{
  int *p = malloc(sizeof(int));
  int y = p != NULL;
  p = NULL;
  // y depends on the value p had before the assignment
  __CPROVER_assert(y == 0, "fails when malloc succeeded");
  return 0;
}
