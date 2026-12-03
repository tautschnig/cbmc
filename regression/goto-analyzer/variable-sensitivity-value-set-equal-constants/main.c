#include <assert.h>

void f(int x)
{
  assert(x != 6);
}

int main()
{
  // Each argument has its own source location; the value set of f::x must
  // still hold each value once, or it exceeds the maximum size of a value set
  // (10) and is compacted into an interval that contains 6.
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  f(5);
  f(7);
  return 0;
}
