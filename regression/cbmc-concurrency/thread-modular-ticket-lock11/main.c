#include <pthread.h>

// a ticket lock whose ticket is a field of the thread's own struct, which
// the pass does not follow: the declaration names the lock
unsigned next, served;
int c;

struct me
{
  unsigned ticket;
};

void *thr(void *arg)
{
  struct me me;
  __CPROVER_atomic_begin();
  __CPROVER_assume(next != (unsigned)-1);
  me.ticket = next;
  next = next + 1;
  __CPROVER_atomic_end();
  while(1)
  {
    // (the wait reads served once per iteration, atomically)
    if(served == me.ticket)
      break;
  }
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
  served = served + 1;
  return 0;
}

int main()
{
  __CPROVER_ticket_lock(&next, &served);
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  return 0;
}
