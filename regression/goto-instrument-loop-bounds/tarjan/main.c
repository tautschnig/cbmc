// loopus-spec Sect. 5.1 E1: [T] Fig. 3.1, p. 38
_Bool nondet_bool(void);
typedef unsigned int uint;

void tarjan(uint n)
{
  uint i = n, j = 0;
  while(i > 0)
  {
    i--;
    j++;
    while(j > 0 && nondet_bool())
      j--;
  }
}

int main()
{
  return 0;
}
