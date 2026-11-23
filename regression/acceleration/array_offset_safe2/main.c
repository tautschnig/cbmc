int main()
{
  int a[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  unsigned n;
  __CPROVER_assume(n >= 6 && n <= 10);

  // The loop writes to a[12], ..., a[13 - n], so all other elements keep
  // their values.
  int i;
  for(i = 12; i > 12 - (int)n; --i)
    a[i] = 1;

  assert(i == 12 - n);
  assert(a[i] == 1);
  assert(a[i - 1] == 1);
}
