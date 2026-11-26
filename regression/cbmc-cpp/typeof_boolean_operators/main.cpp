// Relational, equality and logical operators have type bool in C++
// ([expr.rel], [expr.eq], [expr.log.and], [expr.log.or], [expr.unary.op]),
// which decltype, GCC's __typeof__ and template argument deduction yield.
int which(bool)
{
  return 1;
}

int which(int)
{
  return 2;
}

template <typename T>
unsigned long size_of(T)
{
  return sizeof(T);
}

template <typename T>
int which_deduced(T v)
{
  return which(v);
}

int main()
{
  int x = 1;
  double y = 2.0;

  decltype(x && x) d = x && x;
  __CPROVER_assert(sizeof(d) == sizeof(bool), "decltype of &&");
  __CPROVER_assert(sizeof(decltype(x < y)) == sizeof(bool), "decltype of <");
  __CPROVER_assert(sizeof(decltype(!x)) == sizeof(bool), "decltype of !");
  __CPROVER_assert(which(d) == 1, "decltype: overload for bool");
  decltype(x == y) *pd = &d;
  __CPROVER_assert(*pd, "pointer to bool");

  __CPROVER_assert(size_of(x > 0) == sizeof(bool), "deduced from >");
  __CPROVER_assert(size_of(x || y) == sizeof(bool), "deduced from ||");
  __CPROVER_assert(which_deduced(x != 0) == 1, "deduced: overload for bool");

#ifdef __GNUC__
  __typeof__(x > 0) t = x > 0;
  __CPROVER_assert(sizeof(t) == sizeof(bool), "__typeof__ of >");
  __CPROVER_assert(sizeof(__typeof__(!x)) == sizeof(bool), "__typeof__ of !");
  __CPROVER_assert(which(t) == 1, "__typeof__: overload for bool");
#endif

  return 0;
}
