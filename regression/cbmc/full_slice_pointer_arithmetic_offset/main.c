#include <assert.h>

int a[8];

int main(void)
{
  int *p = a + 4;
  *p = 5;
  assert(a[4] == 5);

  int *q = &a[3];
  *q = 6;
  assert(a[3] == 6);

  void *v = a;
  int *r = (int *)(v + 8);
  *r = 7;
  assert(a[2] == 7);

  return 0;
}
