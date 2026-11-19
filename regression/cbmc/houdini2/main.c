// Without --houdini, a candidate's Boolean is arbitrary: the candidate's
// assertion may fail.
int main()
{
  int x;
  __CPROVER_assert(
    !__CPROVER_candidate("x > 0") || x > 0, "candidate invariant: x > 0");
  return 0;
}
