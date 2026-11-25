int x;

int main()
{
  int n;
  __CPROVER_assume(n <= 100);
  int a[n];
  for(int i = 0; i < n; i++)
    // clang-format off
    __CPROVER_assigns(i, __CPROVER_object_whole(a))
    __CPROVER_loop_invariant(0 <= i && i <= n)
    // clang-format on
    {
      a[i] = 0;
      x = 1;
    }
  return 0;
}
