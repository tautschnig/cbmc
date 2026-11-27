int main(void)
{
  unsigned i = 0;
  unsigned d = 131072u;
  int flag = 0;
  while(i < 131072u)
  {
    // i * d wraps around to 0 exactly once, at i == 65536
    if(i * d == 0u && i != 0u)
      flag = 1;
    i++;
    d--;
  }
  __CPROVER_assert(flag == 1, "the product wraps once");
  return 0;
}
