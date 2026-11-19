// Two candidate invariants of a loop, checked at entry and after each
// iteration (here by hand, as a pass would generate them): i <= n holds,
// i == 0 does not; with the kept one, the assertion after the loop holds.
int main()
{
  unsigned n;
  __CPROVER_assume(n < 10);
  unsigned i = 0;
  __CPROVER_assert(
    !__CPROVER_candidate("i <= n") || i <= n, "candidate invariant: i <= n");
  __CPROVER_assert(
    !__CPROVER_candidate("i == 0") || i == 0, "candidate invariant: i == 0");
  // an arbitrary iteration: havoc, assume the candidates, the body, check
  i = nondet_unsigned();
  __CPROVER_assume(!__CPROVER_candidate("i <= n") || i <= n);
  __CPROVER_assume(!__CPROVER_candidate("i == 0") || i == 0);
  if(i < n)
  {
    i++;
    __CPROVER_assert(
      !__CPROVER_candidate("i <= n") || i <= n, "candidate invariant: i <= n");
    __CPROVER_assert(
      !__CPROVER_candidate("i == 0") || i == 0, "candidate invariant: i == 0");
  }
  else
    __CPROVER_assert(i == n || i > n, "after the loop");
  return 0;
}
