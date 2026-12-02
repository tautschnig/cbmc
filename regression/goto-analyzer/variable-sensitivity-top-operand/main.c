int nondet_int(void);
unsigned long nondet_unsigned_long(void);

int main(void)
{
  unsigned long x = nondet_unsigned_long();
  unsigned long zero = 0;
  unsigned long zero_or_one = nondet_int() ? 0 : 1;

  // x is top, and so is x + 0
  unsigned long z = x + zero;
  __CPROVER_assert(z == 1, "z may be 1");

  // multiplication by zero does not depend on x
  unsigned long w = x * zero;
  __CPROVER_assert(w == 0, "w is 0");

  // x + 0 and x + 1 are top
  unsigned long v = x + zero_or_one;
  __CPROVER_assert(v == 2, "v may be 2");

  return 0;
}
