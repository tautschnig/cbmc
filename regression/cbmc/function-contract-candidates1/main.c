#include <assert.h>
#include <stdlib.h>

int clamp(int x, int lo, int hi)
{
  if(x < lo)
    return lo;
  if(x > hi)
    return hi;
  return x;
}

int *find(int *a, int n, int v)
{
  for(int i = 0; i < n; i++)
    if(a[i] == v)
      return &a[i];
  return a;
}

int main()
{
  int x;
  int a[4] = {1, 2, 3, 4};
  int y = clamp(x, 0, 100);
  assert(y >= 0);
  int *p = find(a, 4, x);
  assert(p != 0);
  return 0;
}
