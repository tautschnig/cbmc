int nondet_int(void);

int main(void)
{
  int n = nondet_int();
  __CPROVER_bool b = n > 0;
  int x;
  if(b)
    x = 1;
  else
    x = 2;
  // x is (b ? 1 : 2), with the value b had before this assignment
  b = !b;
  if(x == 1)
  {
    __CPROVER_assert(!b, "b was flipped");
    __CPROVER_assert(b, "b is not true any more");
  }
  return 0;
}
