// C++20 [expr.cast]: a cast to an array or function type is ill-formed. So
// `(N[i]) - y' and `(N(x)) - y' are a subscript and a call, followed by a
// difference, unless N denotes a type: then the program is ill-formed. The
// parser does not know the members that a class declares later or inherits
// from a base class.
#ifndef __CPROVER__
#  include <cassert>
#  define __CPROVER_assert(c, m) assert(c)
#endif
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
struct later
{
  int subscript(int i) { return (data[i]) - 2; }
  int call(int x) { return (twice(x)) - 1; }
  int data[3];
  static int twice(int v) { return 2 * v; }
};

struct base
{
  int b[2];
  int thrice(int v) { return 3 * v; }
};

struct derived : base
{
  int subscript(int i) { return (b[i]) - 2; }
  int call(int x) { return (thrice(x)) - 1; }
};

int main()
{
  later l;
  l.data[1] = 5;
  __CPROVER_assert(l.subscript(1) == 3, "(data[i]) - 2");
  __CPROVER_assert(l.call(3) == 5, "(twice(x)) - 1");
  derived d;
  d.b[1] = 7;
  __CPROVER_assert(d.subscript(1) == 5, "(b[i]) - 2");
  __CPROVER_assert(d.call(3) == 8, "(thrice(x)) - 1");
  return 0;
}
// clang-format on
