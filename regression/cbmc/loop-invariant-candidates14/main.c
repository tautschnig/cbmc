int nondet_int(void);

int main(void)
{
  int k = 0, x = 0;
  int n = nondet_int();
  __CPROVER_assume(0 <= n && n <= 1000);
  while(k < n)
  {
    // fake loops that share their head
    do
    {
      do
      {
        x++;
      } while(0);
      x--;
    } while(0);
    k++;
  }
  __CPROVER_assert(x == 0, "x == 0");
  return 0;
}
