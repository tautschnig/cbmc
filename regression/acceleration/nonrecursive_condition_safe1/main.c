unsigned nondet_unsigned(void);
int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned x = 0, y = 0;
  for(unsigned i = 0; i < n; i++)
  {
    // y holds the value of x of the previous iteration
    __CPROVER_assume(y != 7);
    y = x;
    x++;
  }
  __CPROVER_assert(x <= 8, "y reaches 7 after 8 iterations");
  return 0;
}
