#include <assert.h>

extern int incomplete[];
int complete;

void entry_function(void)
{
  int *p = incomplete;
  assert(complete == 0);
}
