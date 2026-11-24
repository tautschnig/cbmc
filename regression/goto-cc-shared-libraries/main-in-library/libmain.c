#include <assert.h>

int helper(void);
int initialized = 41;

int main(void)
{
  assert(initialized == 41);
  assert(helper() == 1);
  return 0;
}
