// The members of base classes are names that the parser does not know, so
// it parses each `(N) - ...' below both as a cast and as a difference
// (C++20 [expr.cast]). With eight such names in one expression, it does not
// try all combinations, and reports an error if a name it read as a type in
// a cast does not denote a type.
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
struct base
{
  typedef signed char V;
  int b1, b2, b3, b4, b5, b6, b7;
};

struct derived : base
{
  int f(int y)
  {
    return (b1) - (b2) - (b3) - (b4) - (b5) - (b6) - (b7) - (V) - y;
  }
};

int main()
{
  derived d;
  d.b1 = d.b2 = d.b3 = d.b4 = d.b5 = d.b6 = d.b7 = 1;
  __CPROVER_assert(d.f(1) == -4, "(b1) - ... - (b7) - (V) - y");
  return 0;
}
// clang-format on
