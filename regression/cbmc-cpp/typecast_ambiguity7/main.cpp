// C++20 [expr.cast]: `(N) - y' is a cast of -y if and only if N denotes a
// type. Using-directives make the members of a namespace visible to
// unqualified lookup ([namespace.udir]), using-declarations introduce a name
// that may denote a type or not ([namespace.udecl]); the type checker decides.
#ifndef __CPROVER__
#  include <cassert>
#  define __CPROVER_assert(c, m) assert(c)
#endif
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
namespace n
{
int v = 200;
typedef signed char t;
int twice(int a) { return 2 * a; }
enum { e = 10 };
}

namespace k
{
int z = 200;
typedef signed char s;
int thrice(int a) { return 3 * a; }
}

int h = 7;

namespace p
{
namespace q
{
// visible in p by the using-directive below, where it hides ::h
typedef signed char h;
}
using namespace q;
int r(int y)
{
  return (h) - y;
}
}

using namespace n;

int directive_variable(int y) { return (signed char)(v) - y; }
int directive_type(int y) { return (t) - y; }
int directive_type2(int y) { return (t)(y) - 1; }
int directive_function(int y) { return (twice)(y) - 1; }
int directive_enumerator(int y) { return (e) - y; }

namespace directive
{
using namespace k;
int f(int y)
{
  return (signed char)(z) - y + (s) - y + (thrice)(y);
}
}

namespace declaration
{
using k::z;
using k::s;
using k::thrice;
int variable(int y) { return (signed char)(z) - y; }
int type(int y) { return (s) - y; }
int function(int *p) { return (thrice)(*p) - 1; }
}

int main()
{
  int x = 3;
  __CPROVER_assert(directive_variable(100) == -156, "(signed char)(v) - y");
  __CPROVER_assert(directive_type(200) == 56, "(t) - y");
  __CPROVER_assert(directive_type2(200) == -57, "(t)(y) - 1");
  __CPROVER_assert(directive_function(3) == 5, "(twice)(y) - 1");
  __CPROVER_assert(directive_enumerator(3) == 7, "(e) - y");
  __CPROVER_assert(directive::f(100) == 44, "directive in a namespace");
  __CPROVER_assert(declaration::variable(100) == -156, "using k::z");
  __CPROVER_assert(declaration::type(200) == 56, "using k::s");
  __CPROVER_assert(declaration::function(&x) == 8, "using k::thrice");
  __CPROVER_assert(p::r(200) == 56, "a nominated type hides ::h");
  return 0;
}
// clang-format on
