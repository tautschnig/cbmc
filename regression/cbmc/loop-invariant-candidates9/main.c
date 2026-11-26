int main()
{
  int x = 0;
  int y = 0;
  for(int i = 0; i < 3; i++)
  {
    // (x is 0 where this loop starts in the first iteration only)
    for(int j = 0; j < 2; j++)
      y = x;
    x++;
  }
  __CPROVER_assert(y <= 2, "y is at most 2");
  return 0;
}
