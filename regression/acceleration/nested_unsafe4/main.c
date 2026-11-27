unsigned nondet_unsigned(void);
_Bool nondet_bool(void);

int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned m = nondet_unsigned();
  _Bool flag = nondet_bool();
  unsigned s = 0;

  for(unsigned i = 0; i < n; i++)
  {
    // The inner loop has two paths, each of which is accelerated.
    for(unsigned j = 0; j < m; j++)
    {
      if(flag)
        s += 2;
      else
        s++;
    }
  }

  // Reachable only after 1000 iterations of the outer loop through the
  // summary of the inner loop's first path.
  __CPROVER_assert(n != 1000 || m != 1000 || s != 2000000, "reachable");
  return 0;
}
