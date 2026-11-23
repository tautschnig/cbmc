unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0;
  unsigned i = 0;

  // A triangular nest: s has a closed form of degree 2 in the number of
  // iterations of the outer loop, which the exact closed-form solver finds
  // for the outer path through the summary of the inner loop.
  while(i < n)
  {
    for(unsigned j = 0; j < i; j++)
      s++;
    i++;
  }

  __CPROVER_assert(n != 100 || s == 4950, "triangular sum");
  __CPROVER_assert(n != 100 || s != 4950, "reachable");
  return 0;
}
