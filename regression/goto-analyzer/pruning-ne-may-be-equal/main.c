int nondet_int(void);

int main(void)
{
  int x = nondet_int();
  __CPROVER_assume(x >= 0 && x <= 9);

  // x may or may not be 5, so both branches are reachable
  if(x != 5)
    __CPROVER_assert(0, "x != 5 is reachable");
  else
    __CPROVER_assert(0, "x == 5 is reachable");

  int five = 5;
  if(five != 5)
    __CPROVER_assert(0, "five != 5 is unreachable");

  __CPROVER_assume(x != 5);
  __CPROVER_assert(0, "x != 5 can be assumed");

  return 0;
}
