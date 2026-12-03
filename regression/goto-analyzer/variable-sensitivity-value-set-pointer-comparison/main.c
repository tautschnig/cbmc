#include <assert.h>

int main()
{
  int a[2];
  int *p; // uninitialised, the pointer is top
  int *q = &a[0];

  // None of these comparisons can be decided
  int c = p == 0 ? 0 : 4;
  int d = p != q ? 1 : 2;
  int e = p < q ? 3 : 5;

  assert(c != 2);
  assert(c == 4);
  assert(d != 3);
  assert(e != 4);

  return 0;
}
