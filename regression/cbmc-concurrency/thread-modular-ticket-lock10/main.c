#include <pthread.h>

// Mellor-Crummey and Scott's ticket lock with 16-bit counters, whose
// wrap-around is harmless while fewer than 65,536 threads wait
unsigned short t, s;
int c;

void *thr(void *arg)
{
  unsigned short l;
  __CPROVER_atomic_begin();
  l = t;
  t = l + 1;
  __CPROVER_atomic_end();
  while(1)
  {
    if(s == l)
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
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  return 0;
}
