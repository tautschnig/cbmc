// loopus-spec Sect. 5.1 E4: [T] Fig. 3.7, p. 51
_Bool nondet_bool(void);
typedef unsigned int uint;

void fig3_7(uint n)
{
  int x = n;
  int r = n;
  while(x > 0)
  {
    x = x - 1;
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
