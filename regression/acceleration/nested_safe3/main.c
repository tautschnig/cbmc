unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned y = 1;
  unsigned s = 0;
  unsigned i = 0;

  while(i < n)
  {
    // y has no polynomial closed form, so this loop is not accelerated, and
    // the outer loop cannot be accelerated through a summary of it.
    y = 1;
    for(unsigned j = 0; j < 3; j++)
      y *= 2;
    s++;
    i++;
  }

  __CPROVER_assert(n == 0 || y == 8, "inner loop result");
  __CPROVER_assert(s == n, "outer loop count");
  return 0;
}
