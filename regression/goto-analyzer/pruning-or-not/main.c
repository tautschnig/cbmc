int nondet_int(void);

int main(void)
{
  int x = nondet_int();
  __CPROVER_assume(x >= 0 && x <= 9);

  // Assuming a disjunction must not prune the state with its negation
  int a = x;
  __CPROVER_assume(a < 3 || a > 7);
  __CPROVER_assert(a != 9, "a may be 9");
  __CPROVER_assert(a != 1, "a may be 1");

  // Nor must assuming the negation of a conjunction
  int b = x;
  __CPROVER_assume(!(b >= 3 && b <= 7));
  __CPROVER_assert(b != 9, "b may be 9");

  // Neither operand can hold
  __CPROVER_assume(x == 20 || x == 30);
  __CPROVER_assert(0, "x == 20 || x == 30 cannot hold");

  return 0;
}
