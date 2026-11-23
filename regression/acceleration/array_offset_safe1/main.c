int main()
{
  int a[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  unsigned n;
  __CPROVER_assume(n >= 6 && n <= 10);

  // The loop writes to a[2], ..., a[n + 1], so all other elements keep their
  // values.
  int i;
  for(i = 2; i < 2 + (int)n; ++i)
    a[i] = 1;

  assert(i == n + 2);
  assert(a[i] == 1);
  assert(a[i + 1] == 1);
}
