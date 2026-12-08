int main(void)
{
  unsigned n;
  __CPROVER_assume(n <= 4);
  for(unsigned i = 0; i < n; ++i)
  {
  }
  return 0;
}
