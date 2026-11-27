_Bool nondet_bool(void);

void tarjan(unsigned n)
{
  unsigned i = n, j = 0;
  while(i > 0)
  {
    i--;
    j++;
    while(j > 0 && nondet_bool())
      j--;
  }
}
