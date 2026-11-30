#include <pthread.h>

unsigned t, s;
int c;

void lock(void)
{
  unsigned l;
  __CPROVER_atomic_begin();
  __CPROVER_assume(t != (unsigned)-1);
  l = t;
  t = l + 1;
  __CPROVER_atomic_end();
  while(1)
  {
    if(s == l)
      break;
  }
}

void reset(void)
{
  // a write of t that is no take
  t = 0;
}

void *thr(void *arg)
{
  lock();
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
  s = s + 1;
  return 0;
}

int main()
{
  __CPROVER_ticket_lock(&t, &s);
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  reset();
  return 0;
}
