int main()
{
  int a[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  unsigned n;
  __CPROVER_assume(n >= 6 && n <= 10);

  // More iterations than the unwinding bound: the end of the loop is only
  // reachable via the accelerator.
  int i;
  for(i = 2; i < 2 + (int)n; ++i)
    a[i] = 0;

  assert(a[2] == 1);
}
