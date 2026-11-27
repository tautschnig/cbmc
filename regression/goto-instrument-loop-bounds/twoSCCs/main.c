// loopus-spec Sect. 5.1 E2: [T] Fig. 3.4, p. 47
_Bool nondet_bool(void);
typedef unsigned int uint;

void twoSCCs(uint n, uint m1, uint m2)
{
  int y = n;
  int x;
  if(nondet_bool())
    x = m1;
  else
    x = m2;
  while(y > 0)
  {
    y--;
    x = x + 2;
  }
  int z = x;
  while(z > 0)
    z--;
}

int main()
{
  return 0;
}
