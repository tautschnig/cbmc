#include <pthread.h>
#include <stdlib.h>

// a pool that counts its started threads (as threadpool's started): main
// counts them without the mutex while it starts them, and they count
// themselves down, under the mutex, once main has told them to end
struct pool
{
  pthread_mutex_t lock;
  pthread_t threads[2];
  int shutdown;
  int started;
};

void *worker(void *arg)
{
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  if(pool->shutdown)
  {
    if(pool->started > 0)
      pool->started--;
  }
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

int main()
{
  struct pool *pool = malloc(sizeof(struct pool));
  if(!pool)
    return 0;
  pool->shutdown = 0;
  pool->started = 0;
  pthread_mutex_init(&pool->lock, 0);
  for(int i = 0; i < 2; i++)
  {
    pthread_create(&pool->threads[i], 0, worker, pool);
    pool->started++;
  }
  pthread_mutex_lock(&pool->lock);
  pool->shutdown = 1;
  pthread_mutex_unlock(&pool->lock);
  for(int i = 0; i < 2; i++)
    pthread_join(pool->threads[i], 0);
  return pool->started;
}
