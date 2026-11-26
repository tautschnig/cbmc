#include <assert.h>

struct X
{
  int a;
  int b;
};

struct Y
{
  struct X *x;
};

int base_get(void);
int get_b(struct Y *);
long get_d(void);

int main(void)
{
  struct X x = {1, 2};
  struct Y y = {&x};
  assert(base_get() == 1);
  assert(get_b(&y) == 2);
  assert(get_d() == 4);
  return 0;
}
