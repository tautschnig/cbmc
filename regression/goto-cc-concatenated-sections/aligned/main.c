#include <assert.h>

int g(int);
int h(int);

int main(void)
{
  assert(g(1) == 2);
  assert(h(2) == 4);
  return 0;
}
