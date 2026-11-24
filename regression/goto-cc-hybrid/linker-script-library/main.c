#include <assert.h>

int util(int);
int other(int);

int main(void)
{
  assert(util(1) == 2);
  assert(other(1) == 3);
  return 0;
}
