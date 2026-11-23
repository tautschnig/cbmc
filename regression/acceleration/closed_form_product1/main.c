unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned m = nondet_unsigned();
  unsigned s = 0, t = 0, i = 0;

  while(i < n)
  {
    s += m;
    t += i * m;
    i++;
  }

  // s == m * n and t == m * n * (n - 1) / 2
  __CPROVER_assert(n != 100 || m != 5 || (s == 500 && t == 24750), "holds");
  // fails after 3000 iterations, far beyond the unwinding bound
  __CPROVER_assert(n != 3000 || m != 3 || t != 13495500, "reachable");
  return 0;
}
