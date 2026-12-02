unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned s = 0;
  // The number of iterations is not bounded by a constant: the analysis
  // terminates only if it widens at the loop head.
  for(unsigned i = 0; i < n; ++i)
  {
    for(unsigned k = 0; k < i; ++k)
      s += k;
  }
  __CPROVER_assert(s != 1, "s != 1 after the first loop");

  int j;
  for(j = 0; j < 10; ++j)
    ;
  __CPROVER_assert(j >= 10, "j >= 10 after the second loop");
  // Widening overshoots: the loop head's interval is [0, 21], not [0, 10]
  __CPROVER_assert(j <= 10, "j <= 10 after the second loop");

  return 0;
}
