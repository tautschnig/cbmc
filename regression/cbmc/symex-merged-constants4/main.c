int a, b;
_Bool nondet_bool(void);

int main(void)
{
  int *p = &b;
  if(nondet_bool())
    p = &a;
  // n is (p == &a ? 0 : 1) with the current p: it is propagated, and the
  // assertion simplifies to true
  int n = p == &a ? 0 : 1;
  __CPROVER_assert(n != 2, "n is 0 or 1");
  return 0;
}
