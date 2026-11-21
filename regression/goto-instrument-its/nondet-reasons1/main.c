int a[10];

void f(int n, int *p)
{
  int i = 0;
  while(i < n)
  {
    i = i + a[i % 10] + 1;
    if(*p > 0)
      n--;
  }
}
