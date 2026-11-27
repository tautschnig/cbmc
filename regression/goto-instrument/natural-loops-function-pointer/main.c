static int next(int x)
{
  return x + 1;
}

int (*fp)(int) = next;

int main()
{
  // The loop follows a call through a function pointer.
  int n = fp(1);
  int i = 0;
  while(i < n)
    ++i;
  return i;
}
