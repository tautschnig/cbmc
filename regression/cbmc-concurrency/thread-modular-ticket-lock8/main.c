#include <pthread.h>

// unique identifiers from an atomic fetch-and-increment, and a counter of
// the finished threads that main waits for: no ticket lock, as main does
// not compare the counter with an identifier
unsigned next_id, done;
unsigned ids[2];

void *thr(void *arg)
{
  unsigned id;
  __CPROVER_atomic_begin();
  id = next_id;
  next_id = next_id + 1;
  __CPROVER_atomic_end();
  if(id < 2)
    ids[id] = id;
  __CPROVER_atomic_begin();
  done = done + 1;
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thr, 0);
  pthread_create(&t2, 0, thr, 0);
  unsigned n = 2;
  while(1)
  {
    if(done == n)
      break;
  }
  return 0;
}
