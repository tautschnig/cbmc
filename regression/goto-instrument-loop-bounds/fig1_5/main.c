// loopus-spec Sect. 5.1 E7: [T] Fig. 1.5, p. 17
_Bool nondet_bool(void);

void fig1_5(int n)
{
  int i = n;
  int x = n + 1;
  while(i > 0)
  {
    x--;
    while(x > 0 && nondet_bool())
      x--;
    x++;
    i--;
  }
}

int main()
{
  return 0;
}
