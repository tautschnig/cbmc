_Bool nondet_bool(void);

int m;

void lock(int *m)
{
  if(nondet_bool())
  {
    __CPROVER_assert(!__CPROVER_deadlocked(), "deadlock");
    __CPROVER_blocked_until(*m == 0);
  }
  __CPROVER_assume(*m == 0);
  *m = 1;
}

int main()
{
  lock(&m);
  // the lock is not re-entrant
  lock(&m);
  return 0;
}
