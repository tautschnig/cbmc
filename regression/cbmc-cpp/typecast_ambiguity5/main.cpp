// Whether `(N) - y' is a cast of -y depends on whether N denotes a type
// (C++20 [expr.cast]). The parser reads it as a difference if the
// declarations it has recorded show that N is a variable, function or
// enumerator. These declarations must be the ones that name lookup finds:
// declarations that the parser does not record may hide them, such as
// members declared later in the class (visible in member function bodies,
// [class.mem]), members of base classes ([class.member.lookup]) and names
// made visible by using-directives ([namespace.udir]). A template parameter
// is not visible after its template ([basic.scope.temp]).
#ifndef __CPROVER__
#  include <cassert>
#  define __CPROVER_assert(c, m) assert(c)
#endif
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
int x = 7;   // hidden by the member types named x below
int T = 200; // not hidden by the template parameter T after its template
int h = 7;   // hidden by p::q::h below

template <class T>
struct wrapper
{
  T t;
};

int after_template(int y)
{
  // the variable T
  return (signed char)(T) - y;
}

struct later
{
  // the member type declared below: a cast of -y
  int f(int y) { return (x) - y; }
  typedef signed char x;
};

struct base
{
  typedef signed char x;
};

struct derived : base
{
  // the member type of the base class
  int f(int y) { return (x) - y; }
};

namespace p
{
namespace q
{
typedef signed char h;
}
using namespace q;
// q::h, which the using-directive makes visible in p
int f(int y) { return (h) - y; }
}

struct member_template
{
  template <class U>
  U identity(U u) { return u; }
  typedef signed char x;
  int f(int y);
};

// the member type, declared after a member template
int member_template::f(int y)
{
  return (x) - y;
}

// a parameter does not begin a type-id, so this is a difference, not a cast
// of -2 to an array type
template <class U>
int subscript(U *p)
{
  return (p[1]) - 2;
}

int main()
{
  __CPROVER_assert(after_template(100) == -156, "(signed char)(T) - y");
  later l;
  __CPROVER_assert(l.f(200) == 56, "a later member hides ::x");
  derived d;
  __CPROVER_assert(d.f(200) == 56, "a member of a base class hides ::x");
  __CPROVER_assert(p::f(200) == 56, "a using-directive hides ::h");
  member_template m;
  __CPROVER_assert(m.f(200) == 56, "a member declared after a template");
  int a[2] = {0, 5};
  __CPROVER_assert(subscript<int>(a) == 3, "(p[1]) - 2");
  return 0;
}
// clang-format on
