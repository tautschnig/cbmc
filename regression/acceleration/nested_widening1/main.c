unsigned nondet_unsigned(void);
int main(void)
{
  unsigned n = nondet_unsigned();
  unsigned long steps = 0;
  for(unsigned i = 0; i < n; i++)
  {
    for(unsigned j = 0; j < i; j++)
      steps++;
    steps++;
  }
  __CPROVER_assert(n != 100 || steps == 5050, "steps");
  __CPROVER_assert(n != 100 || steps != 5050, "reachable");
  return 0;
}
