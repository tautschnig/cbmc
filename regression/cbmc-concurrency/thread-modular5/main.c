#include <assert.h>
#include <pthread.h>

pthread_mutex_t m1 = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;
struct
{
  unsigned hits;   // protected by m1
  unsigned misses; // protected by m2
} stats;

_Bool hits_ok(void)
{
  return stats.hits <= 100;
}

_Bool misses_ok(void)
{
  return stats.misses <= 100;
}

void *hit(void *arg)
{
  pthread_mutex_lock(&m1);
  if(stats.hits < 100)
    stats.hits++;
  pthread_mutex_unlock(&m1);
  return 0;
}

void *miss(void *arg)
{
  pthread_mutex_lock(&m2);
  if(stats.misses < 100)
    stats.misses++;
  pthread_mutex_unlock(&m2);
  return 0;
}

void *wrong(void *arg)
{
  pthread_mutex_lock(&m1);
  stats.misses = 0; // protected by m2, not m1
  pthread_mutex_unlock(&m1);
  return 0;
}

int main()
{
  __CPROVER_lock_invariant(&m1, hits_ok, &stats.hits, sizeof(stats.hits));
  __CPROVER_lock_invariant(&m2, misses_ok, &stats.misses, sizeof(stats.misses));
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, hit, 0);
  pthread_create(&t2, 0, miss, 0);
  pthread_create(&t3, 0, wrong, 0);
  return 0;
}
