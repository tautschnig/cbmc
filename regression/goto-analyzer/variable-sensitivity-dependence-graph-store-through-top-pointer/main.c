void prefix(unsigned *a, unsigned n)
{
  for(unsigned i = 1; i < n; i++)
    a[i] = a[i - 1] + a[i];
}

unsigned arr[16];

int main(void)
{
  unsigned n;
  prefix(arr, n);
  return 0;
}
