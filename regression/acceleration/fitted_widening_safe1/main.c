unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned long s = 0;
  unsigned i = 0;

  while(i < n)
  {
    s += i;
    i++;
  }

  __CPROVER_assert(n != 100 || s == 4950, "holds");
  __CPROVER_assert(n != 100 || s != 4950, "reachable");
  return 0;
}
