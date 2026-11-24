#include <assert.h>

int f(int);
int g(int);

int main(void)
{
  assert(f(1) == 2);
  assert(g(1) == 3);
  return 0;
}
