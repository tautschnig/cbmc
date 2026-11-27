int main(void)
{
  char s[101];
  s[100] = 0;
  unsigned i = 0;
  unsigned len;
  while(1)
  {
    // strlen(s), recomputed in every iteration
    len = 0;
    while(s[len] != 0)
      ++len;
    if(i >= len)
      break;
    ++i;
  }
  __CPROVER_assert(i != 100, "deep state reachable");
  return 0;
}
