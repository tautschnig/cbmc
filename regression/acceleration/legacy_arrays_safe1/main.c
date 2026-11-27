int nondet_int(void);
int main(void)
{
  int a[1002];
  int x = nondet_int();
  int j = 1000;
  while(j >= 0 && a[j] > x)
  {
    a[j + 1] = a[j];
    --j;
  }
  __CPROVER_assert(j >= 990, "only unwound iterations");
  return 0;
}
