#include <assert.h>

union small
{
  int a[2];
  char c[8];
};

// wider than field sensitivity's limit on the elements of arrays
union wide
{
  int a[600];
  char c[2400];
};

union small x, y;
union wide wx, wy;

int main()
{
  int i;
  __CPROVER_assume(i >= 0 && i < 2);
  x.a[i] = 5;
  y = x;
  assert(y.a[i] == 5);
  assert(y.a[i] != 5);

  int j;
  __CPROVER_assume(j >= 0 && j < 600);
  wx.a[j] = 7;
  wy = wx;
  assert(wy.a[j] == 7);
  assert(wy.a[j] != 7);

  return 0;
}
