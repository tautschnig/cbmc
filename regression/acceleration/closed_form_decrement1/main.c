unsigned nondet_unsigned(void);

int main(void)
{
  unsigned x = nondet_unsigned();
  unsigned x0 = x;
  unsigned s = 0;

  while(x > 0)
  {
    s += x;
    x--;
  }

  // 100 + 99 + ... + 1 == 5050
  __CPROVER_assert(x0 != 100 || s == 5050, "holds");
  // fails after 3000 iterations, far beyond the unwinding bound
  __CPROVER_assert(x0 != 3000 || s != 4501500, "reachable");
  return 0;
}
