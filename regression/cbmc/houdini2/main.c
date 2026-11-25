// Candidate invariants of a loop, by hand (see houdini1): i == 0 does not
// hold, and j == 0 holds only while i == 0 is assumed. n <= 10 holds.
int main()
{
  unsigned n, i = 0, j = 0;
  __CPROVER_assume(n <= 10);
  __CPROVER_assert(
    !__CPROVER_candidate("i == 0") || i == 0, "candidate invariant: i == 0");
  __CPROVER_assert(
    !__CPROVER_candidate("j == 0") || j == 0, "candidate invariant: j == 0");
  __CPROVER_assert(
    !__CPROVER_candidate("n <= 10") || n <= 10, "candidate invariant: n <= 10");
  // an arbitrary iteration: havoc, assume the candidates, the body, check
  i = nondet_unsigned();
  j = nondet_unsigned();
  __CPROVER_assume(!__CPROVER_candidate("i == 0") || i == 0);
  __CPROVER_assume(!__CPROVER_candidate("j == 0") || j == 0);
  __CPROVER_assume(!__CPROVER_candidate("n <= 10") || n <= 10);
  j = j + i;
  i = i + 1;
  __CPROVER_assert(
    !__CPROVER_candidate("i == 0") || i == 0, "candidate invariant: i == 0");
  __CPROVER_assert(
    !__CPROVER_candidate("j == 0") || j == 0, "candidate invariant: j == 0");
  __CPROVER_assert(
    !__CPROVER_candidate("n <= 10") || n <= 10, "candidate invariant: n <= 10");
  __CPROVER_assert(n <= 10, "n is bounded");
  return 0;
}
