#include <assert.h>

struct S
{
  int x;
  int a[4];
};

struct S s;
struct S arr[4];

int main(void)
{
  int *p = &s.a[2];
  *p = 5;
  assert(s.a[2] == 5);

  int *q = &arr[2].a[1];
  *q = 6;
  assert(arr[2].a[1] == 6);

  return 0;
}
