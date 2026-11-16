#include <pthread.h>

int x;
int m; // 0: free

void *thread(void *arg)
{
  x = 1;
  __CPROVER_atomic_begin();
  m = 1; // locks, never unlocks
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, thread, 0);
  __CPROVER_atomic_begin();
  int ok = m == 0;
  if(ok)
    m = 1;
#ifdef OBSERVE
  // a failing try-lock does not synchronise
  __CPROVER_atomic_observe(!ok);
#endif
  __CPROVER_atomic_end();
  if(!ok)
    return x;
  return 0;
}
