int main()
{
  unsigned long n;
  __CPROVER_assume(n > (1ul << 56));
  char a[n];
  for(int i = 0; i < 1; i++)
    // clang-format off
    __CPROVER_assigns(i, __CPROVER_object_whole(a))
    __CPROVER_loop_invariant(0 <= i && i <= 1)
    // clang-format on
    {
      a[(1ul << 55) + 1] = 0;
    }
  return 0;
}
