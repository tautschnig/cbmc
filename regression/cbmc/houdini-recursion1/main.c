int depth(int n)
{
  return n <= 0 ? 0 : depth(n - 1) + 1;
}

int main()
{
  int x = 0;
  while(x < 3)
    x++;
  return depth(5);
}
