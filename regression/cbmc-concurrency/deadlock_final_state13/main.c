_Bool nondet_bool(void);

int m;
int error;

int main()
{
  __CPROVER_atomic_begin();
  if(nondet_bool())
  {
    // this path writes a shared object and leaves the section
    error = 1;
    __CPROVER_atomic_end();
    return 1;
  }
  // the other path blocks in the section, which has not written anything
  __CPROVER_blocked_until(m == 0);
  m = 1;
  __CPROVER_atomic_end();
  __CPROVER_assert(error == 0, "no error");
  return 0;
}
