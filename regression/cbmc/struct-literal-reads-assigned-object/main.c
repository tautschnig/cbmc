#include <assert.h>

struct S
{
  int a;
  int b;
};

int main(void)
{
  struct S t = {1, 2};
  t = (struct S){t.b, t.a};
  assert(t.a == 2);
  assert(t.b == 1);
  assert(t.b == 2);
  return 0;
}
