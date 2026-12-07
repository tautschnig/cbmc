/* reports a failed check of the Fortran program */
void fail_(int *check)
{
  __CPROVER_assert(0, "check failed");
}

/* reached if the program can read the value 42 */
void found_(void)
{
  __CPROVER_assert(0, "value read");
}
