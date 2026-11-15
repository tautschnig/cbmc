_Bool nondet_bool(void);

int m;

int main()
{
  // the lock is free: no deadlock here
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "first lock");
    __CPROVER_blocked_until(m == 0);
  }
  __CPROVER_assume(m == 0);
  m = 1;

  // the lock is not re-entrant: a deadlock
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "second lock");
    __CPROVER_blocked_until(m == 0);
  }
  __CPROVER_assume(m == 0);
  m = 1;

  return 0;
}
