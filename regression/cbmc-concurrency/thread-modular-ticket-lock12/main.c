#include <pthread.h>

unsigned t, s;
int c;

// the acquisition in a function of its own: the lockset analysis does not
// carry the locks that a callee acquires back to its caller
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

void unlock(void)
{
  s = s + 1;
}

void *thr(void *arg)
{
  lock();
  c = 1;
  __CPROVER_assert(c == 1, "mutual exclusion");
  c = 0;
  unlock();
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  return 0;
}
