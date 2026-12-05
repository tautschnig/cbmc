int increment(int x)
{
  return x + 1;
}

int main(void)
{
  __CPROVER_assert(increment(1) == 2, "increment");
  return 0;
}
