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
  if(j == -1)
  {
    __CPROVER_assert(a[1] > x, "shifted");
    __CPROVER_assert(a[1001] != 7, "deep state reachable");
  }
  return 0;
}
