// loopus-spec Sect. 5.1 E5: [T] Fig. 2.1, p. 28
_Bool nondet_bool(void);

void xnu(int len)
{
  int beg = 0, end = 0, i = 0;
  while(i < len)
  {
    i++;
    if(nondet_bool())
      end = i;
    if(nondet_bool())
    {
      int k = beg;
      while(k < end)
        k++;
      end = i;
      beg = end;
    }
    else if(nondet_bool())
    {
      end = i;
      beg = end;
    }
  }
}

int main()
{
  return 0;
}
