// A triangular loop nest: 1 + n + n * (n - 1) / 2 steps.
unsigned nondet_unsigned(void);

int main()
{
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= N);
  for(unsigned i = 0; i < n; ++i)
    for(unsigned j = 0; j < i; ++j)
      ;
  return 0;
}
