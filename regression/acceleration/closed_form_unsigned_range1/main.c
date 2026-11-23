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
  // s = n (n - 1) / 2 is above 2^31 for n = 70000
  __CPROVER_assert(n != 70000 || s == 2449965000u, "sum");
  __CPROVER_assert(n != 70000 || s != 2449965000u, "reachable");
  return 0;
}
