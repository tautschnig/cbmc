int a_get(void);

int b_get(void)
{
  int r = a_get();
  __CPROVER_assert(r == 1, "a_get returns 1");
  return r + 1;
}
