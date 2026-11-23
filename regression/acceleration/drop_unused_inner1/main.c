int main(void)
{
  char s[100];
  unsigned x = 1;
  unsigned total = 0;
  for(unsigned i = 0; i < 4; ++i)
  {
    unsigned j = 0;
    while(j < 100 && s[j] != 0)
      ++j;
    total += j;
    x *= 3;
  }
  __CPROVER_assert(total <= 400, "bounded");
  return x == 0;
}
