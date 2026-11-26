int main()
{
  int x = 0;
  for(int i = 0; i < 3; i++)
    x = x + 2;
  __CPROVER_assert(x == 0, "x is 0");
  return 0;
}
