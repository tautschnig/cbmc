int main()
{
  int x;
  int y = x + 1;
  __CPROVER_assert(x != 3, "first");
  __CPROVER_assert(y != 7, "second");
  __CPROVER_assert(x != y, "holds");
}
