unsigned nondet_unsigned(void);
int nondet_int(void);
int main(void)
{
  unsigned n = nondet_unsigned();
  int y = 1;
  for(unsigned i = 0; i < n; i++)
  {
    int x = nondet_int();
    __CPROVER_assume(x > 0);
    y = x;
  }
  __CPROVER_assert(y > 0, "y is positive");
  __CPROVER_assert(n != 1000 || y != 5, "reachable");
  return 0;
}
