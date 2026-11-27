// A candidate invariant (__CPROVER_candidate): only Houdini's checker
// decides it; the options of the other checkers are rejected.
int main()
{
  int i = 0;
  __CPROVER_assert(
    !__CPROVER_candidate("i == 0") || i == 0, "candidate invariant: i == 0");
  return 0;
}
