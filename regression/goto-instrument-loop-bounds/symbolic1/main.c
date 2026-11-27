// [T] Sect. 4.1.4: symbolic increments
void symbolic(unsigned n, unsigned m)
{
  unsigned x = 0;
  for(unsigned i = 0; i < n; i++)
    x = x + m;
  while(x > 0)
    x--;
}

int main()
{
  return 0;
}
