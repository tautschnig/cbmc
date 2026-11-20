#include <assert.h>

int main()
{
  int x;
  // a candidate checked on some paths only, but assumed on all: Houdini
  // keeps it, and the assumption cuts off the paths with x == 0
  if(x > 0)
  {
    __CPROVER_assert(
      !__CPROVER_candidate("x != 0") || x != 0, "candidate invariant: x != 0");
  }
  __CPROVER_assume(!__CPROVER_candidate("x != 0") || x != 0);
  if(x == 0)
    assert(x != 0);
  assert(x != 0);
  return 0;
}
