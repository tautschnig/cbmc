// loopus-spec Sect. 5.1 E3: [T] Fig. 3.8, p. 55
_Bool nondet_bool(void);
typedef unsigned int uint;

void xnuSimple(uint n)
{
  int x = n;
  int r = 0;
  while(x > 0)
  {
    x = x - 1;
    r = r + 1;
    if(nondet_bool())
    {
      int p = r;
      while(p > 0)
        p--;
      r = 0;
    }
  }
}

int main()
{
  return 0;
}
