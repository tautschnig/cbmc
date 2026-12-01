int x;

int main(void)
{
  int *p = &x;
  int *q;
  int c;
  if(c)
    p = q;
  __CPROVER_assert(p == &x, "p == &x");
  return 0;
}
