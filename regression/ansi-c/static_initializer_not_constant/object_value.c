#include <assert.h>
int z = 1;
static int b = z;
int main(void)
{
  assert(b == 1);
  return 0;
}
