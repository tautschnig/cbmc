/* reports a failed check of the Fortran program */
void fail_(int *check)
{
  __CPROVER_assert(0, "check failed");
}
