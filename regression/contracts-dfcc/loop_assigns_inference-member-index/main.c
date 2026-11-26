struct S
{
  int a[4];
  int i;
};

struct S s;

int main()
{
  s.i = 0;
  while(s.i < 4)
    // clang-format off
    __CPROVER_loop_invariant(0 <= s.i && s.i <= 4)
    // clang-format on
    {
      s.a[s.i] = 1;
      s.i++;
    }
  return 0;
}
