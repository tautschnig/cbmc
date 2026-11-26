#include <assert.h>

struct foo
{
  int x;
  int y[];
};

// GCC extension: static initialization of a flexible array member. The object
// holds the initialized elements, but its type, and sizeof, do not include them.
struct foo a = {1, {2, 3, 4}};
struct foo empty = {1};

int main(void)
{
  assert(sizeof(a) == sizeof(struct foo));
  assert(sizeof(a) == sizeof(int));
  assert(__CPROVER_OBJECT_SIZE(&a) == sizeof(struct foo) + 3 * sizeof(int));
  assert(__CPROVER_OBJECT_SIZE(&empty) == sizeof(struct foo));

  assert(a.y[2] == 4);
  int *p = a.y;
  assert(p[2] == 4);
  struct foo *f = (struct foo *)&a;
  assert(f->y[1] == 3);
  f->y[2] = 5;
  assert(a.y[2] == 5);
  return 0;
}
