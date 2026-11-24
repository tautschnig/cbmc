#include <assert.h>

struct S
{
  int x;
};

struct H
{
  union
  {
    struct S *s;
    int i;
  } u;
};

int other(void);

int main(void)
{
  struct S s = {1};
  struct H h = {{&s}};
  assert(h.u.s->x == 1);
  assert(other() == 3);
  return 0;
}
