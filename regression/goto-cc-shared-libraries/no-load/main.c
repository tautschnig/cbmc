#include <assert.h>

int b_get(int x);

int main(void)
{
  int r = b_get(1);
  assert(r == 4);
  return 0;
}
