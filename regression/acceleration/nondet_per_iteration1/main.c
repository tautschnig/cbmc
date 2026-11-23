unsigned nondet_unsigned(void);
int nondet_int(void);
int main(void)
{
  int a[1000];
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= 1000);
  for(unsigned i = 0; i < n; ++i)
    a[i] = nondet_int();
  if(n == 1000)
  {
    __CPROVER_assert(
      !(a[0] > a[500] && a[500] > a[999]), "decreasing contents reachable");
  }
  return 0;
}
