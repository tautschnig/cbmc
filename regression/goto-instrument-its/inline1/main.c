int dec(int x)
{
  return x - 1;
}

void f(int n)
{
  while(n > 0)
    n = dec(n);
}
