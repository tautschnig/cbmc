/* reports a failed check of the Fortran program */
void fail_(int *check)
{
  __CPROVER_assert(0, "check failed");
}

/* reached if an undefined variable may have the value tested */
void found_(void)
{
  __CPROVER_assert(0, "undefined value");
}
