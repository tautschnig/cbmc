#include <assert.h>

// T names a different type than in module.c, but struct S and struct R are
// the same types as there
typedef long T;

struct S
{
  T x;
};

struct R
{
  struct S *s;
};

int module_get(struct R *r);

int main(void)
{
  struct S s = {42};
  struct R r = {&s};
  assert(module_get(&r) == 42);
  return 0;
}
