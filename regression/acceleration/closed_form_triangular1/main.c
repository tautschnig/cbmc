unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0, i = 0;

  while(i < n)
  {
    s += i;
    i++;
  }

  // 0 + 1 + ... + 99 == 4950
  __CPROVER_assert(n != 100 || s == 4950, "holds");
  // fails after 3000 iterations, far beyond the unwinding bound
  __CPROVER_assert(n != 3000 || s != 4498500, "reachable");
  return 0;
}
