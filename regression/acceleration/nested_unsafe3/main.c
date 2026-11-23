unsigned nondet_unsigned(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned m = nondet_unsigned();
  unsigned s = 0;

  for(unsigned i = 0; i < n; i++)
  {
    for(unsigned j = 0; j < m; j++)
    {
      for(unsigned k = 0; k < 10; k++)
        s++;
    }
  }

  // Reachable only after 1000 iterations of the outermost loop.
  __CPROVER_assert(n != 1000 || m != 1000 || s != 10000000, "reachable");
  return 0;
}
