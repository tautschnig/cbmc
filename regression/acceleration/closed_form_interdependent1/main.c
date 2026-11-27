unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned i = 0, s = 0, t = 0;

  // t depends on s, which depends on i: t is cubic in the iteration count
  while(i < n)
  {
    t += s;
    s += i;
    i++;
  }

  // s == n * (n - 1) / 2 and t == n * (n - 1) * (n - 2) / 6
  __CPROVER_assert(n != 100 || (s == 4950 && t == 161700), "holds");
  // fails after 1000 iterations, far beyond the unwinding bound
  __CPROVER_assert(n != 1000 || t != 166167000, "reachable");
  return 0;
}
