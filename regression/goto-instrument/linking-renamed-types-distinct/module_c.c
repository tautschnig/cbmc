#include <assert.h>

struct X
{
  int a;
  char c[3];
  long d;
};

struct Y
{
  struct X *x;
};

long get_d(void)
{
  struct X x = {1, {'c'}, 4};
  struct Y y = {&x};
  assert((char *)&x.d - (char *)&x >= 7);
  return y.x->c[0] == 'c' ? y.x->d : 0;
}
