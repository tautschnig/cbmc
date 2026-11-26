// N5008 [expr.cast]: `(T)(x) op y' casts x and then applies the binary
// operator; `(x) op y' is a cast of `op y' only if x names a type.
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
typedef signed char T;

int twice(int a)
{
  return 2 * a;
}

int g = 200;

enum
{
  E = 200
};

struct s
{
  int m;
};

// a function hides a class of the same name (N5008 [basic.scope.hiding]/2)
int s(int v)
{
  return v + 1;
}

struct counter
{
  int m;
  int member_minus(int y);
};

int counter::member_minus(int y)
{
  // m is a member; the function is defined outside its class
  return (T)(m) - y;
}

namespace n
{
int v = 200;
}

template <typename U>
int template_minus(U x, int y)
{
  return (U)(x) - y;
}

int pointer_difference(char *o, char *q)
{
  return (char *)(o) - (char *)q;
}

int main()
{
  int x = 200, y = 200, m = 256;
  int *p = &x;

  __CPROVER_assert((T)(x) - y == -256, "(T)(x) - y");
  __CPROVER_assert((T)(x) + y == 144, "(T)(x) + y");
  __CPROVER_assert((T)(x) * y == -11200, "(T)(x) * y");
  __CPROVER_assert((T)*p == -56, "(T)*p");
  __CPROVER_assert(((T)(x) & m) == 256, "(T)(x) & m");
  __CPROVER_assert((twice)(x) - y == 200, "(twice)(x) - y");
  __CPROVER_assert((twice)(*p) == 400, "(twice)(*p)");
  __CPROVER_assert((x) - y * 2 == -200, "(x) - y * 2");
  __CPROVER_assert(2 * (x) - y == 200, "2 * (x) - y");
  __CPROVER_assert(-(x) - y == -400, "-(x) - y");
  __CPROVER_assert((T) - x == 56, "(T) - x");
  __CPROVER_assert((T) + x == -56, "(T) + x");
  __CPROVER_assert((long) & x == (long)p, "(long) & x");
  __CPROVER_assert(((x) & y == 200) == 0, "(x) & y == 200");
  __CPROVER_assert((long)(x)-1000L * 1000 == -999800, "(long)(x) - ...");
  __CPROVER_assert((T)(g) - y == -256, "global");
  __CPROVER_assert((T)(E) - y == -256, "enumerator");
  __CPROVER_assert((s)(1) - 1 == 1, "function hiding a class");
  __CPROVER_assert((T)(n::v) - 1 == -57, "qualified name");

  counter c;
  c.m = 200;
  __CPROVER_assert(c.member_minus(y) == -256, "member");
  __CPROVER_assert(template_minus<T>(200, y) == -256, "template");

  char buffer[8];
  __CPROVER_assert(pointer_difference(buffer + 5, buffer) == 5, "pointers");

  {
    // a variable hides the typedef T
    int T = 7;
    __CPROVER_assert((T) - 1 == 6, "variable hiding a type");
  }
  __CPROVER_assert((T) - 1 == -1, "the type again");

  return 0;
}
// clang-format on
