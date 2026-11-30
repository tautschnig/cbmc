#include <pthread.h>
#include <stdatomic.h>
atomic_uint next_ticket;
atomic_uint now_serving;
int c;
void lock(void)
{
  unsigned my = atomic_fetch_add(&next_ticket, 1);
  while(atomic_load(&now_serving) != my)
    ;
}
void unlock(void)
{
  atomic_fetch_add(&now_serving, 1);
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
