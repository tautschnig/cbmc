unsigned nondet_unsigned(void);
int nondet_int(void);
int main(void)
{
  int a[1000];
  int key = nondet_int();
  unsigned n = nondet_unsigned();
  unsigned s = 0;
  for(unsigned i = 0; i < n; ++i)
  {
    unsigned j = 0;
    while(j < 1000 && a[j] != key)
      ++j;
    s += j;
  }
  __CPROVER_assert(n != 1000 || s <= 1000000, "bounded");
  __CPROVER_assert(n != 1000 || s != 1000000, "deep state reachable");
  return 0;
}
