#include <pthread.h>
#include <stdlib.h>

// main keeps its threads' identities in an array of the object that it
// gives them, which they never access: main's own while they run
struct pool
{
  pthread_mutex_t lock;
  pthread_t threads[2];
  int count;
};

void *worker(void *arg)
{
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  if(pool->count < 2)
    pool->count++;
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

int main()
{
  struct pool *pool = malloc(sizeof(struct pool));
  if(!pool)
    return 0;
  pool->count = 0;
  pthread_mutex_init(&pool->lock, 0);
  for(int i = 0; i < 2; i++)
    pthread_create(&pool->threads[i], 0, worker, pool);
  for(int i = 0; i < 2; i++)
    pthread_join(pool->threads[i], 0);
  return 0;
}
