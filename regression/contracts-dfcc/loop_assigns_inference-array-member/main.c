struct S
{
  int a[4];
  int b;
};

struct S s;

int main()
{
  s.b = 0;
  for(int i = 0; i < 4; i++)
    // clang-format off
    __CPROVER_loop_invariant(0 <= i && i <= 4)
    // clang-format on
    {
      s.a[i] = 1;
    }
  __CPROVER_assert(s.b == 0, "s.b unchanged");
  return 0;
}
