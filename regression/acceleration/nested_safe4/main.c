unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0;
  unsigned i = 0;

  // A triangular nest: s has no closed form of degree 1 in the number of
  // iterations of the outer loop, so only the inner loop is accelerated.
  while(i < n)
  {
    for(unsigned j = 0; j < i; j++)
      s++;
    i++;
  }

  __CPROVER_assert(2 * s == n * (n - 1) || n == 0, "triangular sum");
  return 0;
}
