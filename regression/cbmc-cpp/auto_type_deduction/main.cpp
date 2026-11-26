// C++11 auto: the type of the object is deduced from its initializer
// ([dcl.type.auto.deduct], [temp.deduct.call]p2)
struct C
{
  int v;
  C(int x) : v(x)
  {
  }
  C(const C &other) : v(other.v + 1)
  {
  }
};

int f(int x)
{
  return x + 1;
}

auto g = 1.5;

int main()
{
  auto d = 1.5;
  __CPROVER_assert(sizeof(d) == sizeof(double), "double");
  __CPROVER_assert(d == 1.5, "double value");
  __CPROVER_assert(sizeof(g) == sizeof(double), "file scope");
  auto ll = 1LL;
  __CPROVER_assert(sizeof(ll) == sizeof(long long), "long long");

  // relational, equality and logical operators have type bool
  int x = 1;
  auto b = x > 0;
  __CPROVER_assert(sizeof(b) == sizeof(bool), "comparison");
  const auto nb = !x;
  __CPROVER_assert(sizeof(nb) == sizeof(bool), "logical negation");

  // top-level qualifiers are dropped
  const int ci = 3;
  auto a = ci;
  a = 4;

  // arrays and functions decay to pointers
  int arr[3] = {1, 2, 3};
  auto p = arr;
  __CPROVER_assert(sizeof(p) == sizeof(int *), "array decays");
  __CPROVER_assert(p[2] == 3, "array element");
  auto s = "abc";
  __CPROVER_assert(sizeof(s) == sizeof(char *), "string literal decays");
  auto fp = f;
  __CPROVER_assert(fp(1) == 2, "function decays");

  // qualifiers of the type pointed to are kept
  const int *cp = arr;
  auto q = cp;
  auto *q2 = cp;
  __CPROVER_assert(*q == 1 && *q2 == 1, "pointer to const");

  auto &r = a;
  r = 5;
  __CPROVER_assert(a == 5, "reference");

  // class types are copied using the copy constructor
  C c1(1);
  auto c2 = c1;
  __CPROVER_assert(c2.v == 2, "copy constructor");

  __CPROVER_assert(a == 4, "fails: a is 5");
  return 0;
}
