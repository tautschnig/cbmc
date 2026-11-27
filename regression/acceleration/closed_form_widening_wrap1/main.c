int main(void)
{
  unsigned long s = 0;
  unsigned i = 0xfffffff0u;
  for(unsigned k = 0; k < 32; k++)
  {
    s += i;
    i++;
  }
  // i wraps around after 16 iterations
  __CPROVER_assert(s == 68719476720ul, "sum");
  __CPROVER_assert(s != 68719476720ul, "reachable");
  return 0;
}
