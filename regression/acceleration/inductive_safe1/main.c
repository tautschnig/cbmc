unsigned nondet_unsigned(void);
int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0;
  unsigned i = 0;
  while(i < n)
  {
    s += i;
    i++;
  }
  __CPROVER_assert(n != 3 || s == 3, "sum");
  __CPROVER_assert(n != 1000 || s != 499500, "reachable");
  return 0;
}
