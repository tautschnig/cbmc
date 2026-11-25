// C++20 [expr.cast]: `(N) - y' is a cast of -y if and only if N denotes a
// type. In a template, a name that depends on a template parameter denotes a
// type only if preceded by `typename' ([temp.res]/2); members of a dependent
// base class are not found by unqualified lookup ([temp.dep]/4), but by
// `this->' or qualified names. Members declared later in a class template
// are visible in its member function bodies ([class.mem]).
#ifndef __CPROVER__
#  include <cassert>
#  define __CPROVER_assert(c, m) assert(c)
#endif
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
template <class T>
struct tbase
{
  int x;
  typedef signed char type;
};

template <class T>
struct tderived : tbase<T>
{
  int a(int y) { return (signed char)(this->x) - y; }
  int b(int y) { return (tbase<T>::x) - y; }
  int c(int y) { return (signed char)(tbase<T>::x) - y; }
  int d(int y) { return (typename tbase<T>::type) - y; }
  int e(int y) { return (typename tbase<T>::type)(y) - 1; }
  int f(int y) { return (T) - y; }
  int g(int y) { return (signed char)(later) - y; }
  int h(int y) { return (later_type) - y; }
  int later;
  typedef T later_type;
};

template <int N>
int non_type_parameter(int y)
{
  return (N) - y;
}

template <class T>
int type_parameter(int y)
{
  return (T) - y;
}

int main()
{
  tderived<signed char> o;
  o.x = 200;
  o.later = 200;
  __CPROVER_assert(o.a(100) == -156, "(signed char)(this->x) - y");
  __CPROVER_assert(o.b(100) == 100, "(tbase<T>::x) - y");
  __CPROVER_assert(o.c(100) == -156, "(signed char)(tbase<T>::x) - y");
  __CPROVER_assert(o.d(200) == 56, "(typename tbase<T>::type) - y");
  __CPROVER_assert(o.e(200) == -57, "(typename tbase<T>::type)(y) - 1");
  __CPROVER_assert(o.f(200) == 56, "(T) - y");
  __CPROVER_assert(o.g(100) == -156, "(signed char)(later) - y");
  __CPROVER_assert(o.h(200) == 56, "(later_type) - y");
  __CPROVER_assert(non_type_parameter<10>(3) == 7, "(N) - y");
  __CPROVER_assert(type_parameter<signed char>(200) == 56, "(T) - y");
  return 0;
}
// clang-format on
