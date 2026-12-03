struct incomplete;

void set(int (*p)[], int i, int v)
{
  (*p)[i] = v;
}

char first_byte(struct incomplete *s)
{
  return *(char *)s;
}

int main()
{
  int a[2] = {0, 0};
  set(&a, 1, 3);
  __CPROVER_assert(a[1] == 3, "a[1] is set");

  int b[1];
  set(&b, 1, 3);

  char c[2] = {1, 2};
  __CPROVER_assert(first_byte((struct incomplete *)c) == 2, "first byte");

  return 0;
}
