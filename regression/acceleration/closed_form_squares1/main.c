unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0, i = 0;

  while(i < n)
  {
    s += i * i;
    i++;
  }

  // 0^2 + 1^2 + ... + 99^2 == 328350
  __CPROVER_assert(n != 100 || s == 328350, "holds");
  // fails after 1000 iterations, far beyond the unwinding bound
  __CPROVER_assert(n != 1000 || s != 332833500, "reachable");
  return 0;
}
