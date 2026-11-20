#include <assert.h>
#include <pthread.h>

pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t c = PTHREAD_COND_INITIALIZER;
unsigned config; // written under rw for writing, read under rw for reading
unsigned items;  // protected by m
unsigned limit = 4;

_Bool config_ok(void)
{
  return config <= 10;
}

_Bool items_ok(void)
{
  return items <= limit;
}

void *writer(void *arg)
{
  pthread_rwlock_wrlock(&rw);
  if(config < 10)
    config++;
  pthread_rwlock_unlock(&rw);
  return 0;
}

void *reader(void *arg)
{
  pthread_rwlock_rdlock(&rw);
  assert(config <= 10);
  pthread_rwlock_unlock(&rw);
  return 0;
}

void *bad_reader(void *arg)
{
  pthread_rwlock_rdlock(&rw);
  config = 0; // a write under the lock for reading
  pthread_rwlock_unlock(&rw);
  return 0;
}

void *producer(void *arg)
{
  if(pthread_mutex_trylock(&m) == 0)
  {
    if(items < limit)
      items++;
    pthread_cond_signal(&c);
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void *consumer(void *arg)
{
  pthread_mutex_lock(&m);
  while(items == 0)
    pthread_cond_wait(&c, &m);
  // others ran while it waited: items is arbitrary, but in its invariant
  assert(items <= limit);
  items--;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  __CPROVER_lock_invariant(&rw, config_ok, &config, sizeof(config));
  __CPROVER_lock_invariant(&m, items_ok, &items, sizeof(items));
  pthread_t t[5];
  pthread_create(&t[0], 0, writer, 0);
  pthread_create(&t[1], 0, reader, 0);
  pthread_create(&t[2], 0, bad_reader, 0);
  pthread_create(&t[3], 0, producer, 0);
  pthread_create(&t[4], 0, consumer, 0);
  return 0;
}
