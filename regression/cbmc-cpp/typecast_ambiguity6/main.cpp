// C++20 [expr.cast]: `(N) - y' is a cast of -y if and only if N denotes a
// type, and so are `(N) + y', `(N) * p', `(N) & m' and `(N)(y)'. Inline
// member function bodies are complete-class contexts ([class.mem]), in which
// the members declared later in the class are visible, and the members of
// base classes are found by unqualified lookup ([class.member.lookup]); both
// hide the names of enclosing scopes.
#ifndef __CPROVER__
#  include <cassert>
#  define __CPROVER_assert(c, m) assert(c)
#endif
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
int hidden_variable = 7;              // hidden by member types below
typedef signed char hidden_type;      // hidden by member variables below

struct pair
{
  int first;
};

struct later
{
  int data(int y) const { return (int)(count) - y; }
  int data2(int y) const { return (signed char)(count) - y; }
  int data3(int y) const { return (count) - y * 2; }
  int data4(int *p) const { return (count) * *p; }
  int data5(int m) const { return (count) & m; }
  int type(int y) const { return (T) - y; }
  int type2(int y) const { return (T)(y) - 1; }
  int type3(int *p) const { return (T) * p; }
  int function(int y) const { return (twice)(y) - 1; }
  int function2(int *p) const { return (twice)(*p); }
  int enumerator(int y) const { return (E) - y; }
  int hides_type(int y) const { return (hidden_type) - y; }
  int hides_variable(int y) const { return (hidden_variable) - y; }
  struct nested
  {
    // a complete-class context of the enclosing class, too
    int f(int y) const { return (limit) - y; }
    int g(int y) const { return (T) - y; }
  };
  unsigned count;
  typedef signed char T;
  static int twice(int v) { return 2 * v; }
  enum { E = 10 };
  int hidden_type;
  typedef signed char hidden_variable;
  static const int limit = 50;
};

struct base
{
  int b;
  typedef signed char V;
  static int thrice(int v) { return 3 * v; }
  enum { F = 20 };
  int hidden_type;
  typedef signed char hidden_variable;
  int scale(int v) { return v + 1; }
  pair scale(pair p) { pair r; r.first = 10 * p.first; return r; }
};

struct derived : base
{
  int data(int y) { return (signed char)(b) - y; }
  int data2(int y) { return (b) - y; }
  int type(int y) { return (V) - y; }
  int type2(int y) { return (V)(y) - 1; }
  int function(int y) { return (thrice)(y) - 1; }
  int function2(int *p) { return (thrice)(*p); }
  int enumerator(int y) { return (F) - y; }
  int hides_type(int y) { return (hidden_type) - y; }
  int hides_variable(int y) { return (hidden_variable) - y; }
  // scale(p).first, not scale(p.first)
  int member_of_result(pair p) { return (scale)(p).first; }
  // three names whose kind only lookup tells
  int three(int y) { return (b) - (V)(y) - (thrice)(y); }
  int outside(int y);
};

// the body of a member function defined outside its class
int derived::outside(int y)
{
  return (signed char)(b) - y;
}

int main()
{
  int v = 3;
  later l;
  l.count = 200;
  l.hidden_type = 100;
  __CPROVER_assert(l.data(100) == 100, "(int)(count) - y");
  __CPROVER_assert(l.data2(100) == -156, "(signed char)(count) - y");
  __CPROVER_assert(l.data3(30) == 140, "(count) - y * 2");
  __CPROVER_assert(l.data4(&v) == 600, "(count) * *p");
  __CPROVER_assert(l.data5(72) == 72, "(count) & m");
  __CPROVER_assert(l.type(200) == 56, "(T) - y");
  __CPROVER_assert(l.type2(200) == -57, "(T)(y) - 1");
  __CPROVER_assert(l.function(3) == 5, "(twice)(y) - 1");
  __CPROVER_assert(l.function2(&v) == 6, "(twice)(*p)");
  __CPROVER_assert(l.enumerator(3) == 7, "(E) - y");
  __CPROVER_assert(l.hides_type(30) == 70, "member variable hides a type");
  __CPROVER_assert(l.hides_variable(200) == 56, "member type hides a variable");
  int w = 200;
  __CPROVER_assert(l.type3(&w) == -56, "(T) * p");
  later::nested n;
  __CPROVER_assert(n.f(8) == 42, "nested class: (limit) - y");
  __CPROVER_assert(n.g(200) == 56, "nested class: (T) - y");

  derived d;
  d.b = 200;
  d.hidden_type = 100;
  __CPROVER_assert(d.data(100) == -156, "(signed char)(b) - y");
  __CPROVER_assert(d.data2(100) == 100, "(b) - y");
  __CPROVER_assert(d.type(200) == 56, "(V) - y");
  __CPROVER_assert(d.type2(200) == -57, "(V)(y) - 1");
  __CPROVER_assert(d.function(3) == 8, "(thrice)(y) - 1");
  __CPROVER_assert(d.function2(&v) == 9, "(thrice)(*p)");
  __CPROVER_assert(d.enumerator(3) == 17, "(F) - y");
  __CPROVER_assert(d.hides_type(30) == 70, "base variable hides a type");
  __CPROVER_assert(d.hides_variable(200) == 56, "base type hides a variable");
  pair p;
  p.first = 2;
  __CPROVER_assert(d.member_of_result(p) == 20, "(scale)(p).first");
  __CPROVER_assert(d.three(200) == -344, "(b) - (V)(y) - (thrice)(y)");
  __CPROVER_assert(d.outside(100) == -156, "defined outside the class");
  return 0;
}
// clang-format on
