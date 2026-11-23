// loopus-spec Sect. 5.1 E6: [T] Fig. 3.14, p. 66
_Bool nondet_bool(void);
typedef unsigned int uint;

void s_SFD_process(uint n)
{
  uint p = n;
  uint m = 0;
  while(p > 0)
  {
    p--;
    if(nondet_bool())
      m++;
    else if(m > 0)
    {
      do
      {
        m--;
      } while(m > 0 && nondet_bool());
      p++;
    }
  }
}

int main()
{
  return 0;
}
