void copy(unsigned *d, const unsigned *s, unsigned n)
{
  for(unsigned i = 0; i < n; i++)
    d[i] = s[i];
}

void prefix(unsigned *a, unsigned n)
{
  for(unsigned i = 1; i < n; i++)
    a[i] = a[i - 1] + a[i];
}

int x, y;

void set(int *p, int i)
{
  // p points to x or y, which makes the dereference bind p + i to a fresh
  // symbol
  *(p + i) = 1;
  i = i + 1;
}

unsigned a[4], b[4];

int main(void)
{
  copy(a, b, 4);
  prefix(a, 4);
  set(&x, 0);
  set(&y, 0);
  return 0;
}
