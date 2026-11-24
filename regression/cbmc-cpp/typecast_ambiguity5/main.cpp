// The members of a base class are names whose declarations the parser does
// not record. If such a name turns out not to be a type, the type checker
// rewrites `(x) - y' into a binary expression, which is right only if no
// other operator binds x or y more tightly.
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
struct pair
{
  int first;
};

struct base
{
  int x;
  int twice(int v)
  {
    return 2 * v;
  }
  int scale(int v)
  {
    return v + 1;
  }
  pair scale(pair p)
  {
    pair r;
    r.first = 10 * p.first;
    return r;
  }
};

struct derived : base
{
  int minus(int y)
  {
    return (x) - y;
  }
  int call(int *p)
  {
    return (twice)(*p) - 1;
  }
#ifdef CAST
  int cast_minus(int y)
  {
    return (signed char)(x) - y;
  }
#endif
#ifdef CALL
  int member_of_result(pair p)
  {
    // scale(p).first, not scale(p.first)
    return (scale)(p).first;
  }
#endif
};

int main()
{
  derived d;
  d.x = 200;
  int v = 3;
  __CPROVER_assert(d.minus(100) == 100, "(x) - y");
  __CPROVER_assert(d.call(&v) == 5, "(twice)(*p) - 1");
  return 0;
}
// clang-format on
