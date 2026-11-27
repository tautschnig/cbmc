unsigned nondet_unsigned(void);
int nondet_int(void);
int main(void)
{
  int a[1000];
  int last = 0;
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= 1000);
  for(unsigned i = 0; i < n; ++i)
  {
    int x = nondet_int();
    __CPROVER_assume(x > 0);
    a[i] = x;
    last = x;
  }
  if(n == 1000)
  {
    __CPROVER_assert(a[0] > 0 && a[999] > 0, "written values are positive");
    __CPROVER_assert(last == a[999], "last value");
    __CPROVER_assert(!(a[0] > a[999] && a[999] == last), "distinct values");
  }
  return 0;
}
