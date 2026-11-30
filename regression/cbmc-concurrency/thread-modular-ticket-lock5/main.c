#include <pthread.h>

unsigned t, s;
int c;

void *thr(void *arg)
{
  unsigned l;
  __CPROVER_atomic_begin();
  __CPROVER_assume(t != (unsigned)-1);
  l = t;
  t = l + 1;
  __CPROVER_atomic_end();
  while(1)
  {
    // (whatever the thread's ticket)
    if(s == 0)
      break;
  }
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
  return 0;
}
