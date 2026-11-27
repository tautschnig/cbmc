unsigned nondet_unsigned(void);
int main(void)
{
  int a[1002];
  a[500] = 5;
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= 1000);
  unsigned i = 0;
  while(i < n && a[i + 1] != 5)
  {
    a[i] = 0;
    ++i;
  }
  __CPROVER_assert(i <= 499, "stops before the marker");
  __CPROVER_assert(i != 499, "marker reachable");
  return 0;
}
