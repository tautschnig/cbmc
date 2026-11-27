unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  __CPROVER_assume(n <= N);
  unsigned sum = 0;
  for(unsigned i = 0; i < n; ++i)
    sum += 2;
  return (int)sum;
}
