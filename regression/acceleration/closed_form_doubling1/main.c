unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned i = 0, x = 1;

  // x has no polynomial closed form
  while(i < n)
  {
    x *= 2;
    i++;
  }

  __CPROVER_assert(n != 3 || x == 8, "holds");
  __CPROVER_assert(n != 3000 || x != 0, "unreachable within the bound");
  return 0;
}
