#include <pthread.h>
#include <stdlib.h>

// the threads clear the identities that main keeps in an array of the
// object that it gives them, under its mutex, while main's pthread_create
// writes the next identity without it: a race
struct pool
{
  pthread_mutex_t lock;
  pthread_t threads[2];
};

void *worker(void *arg)
{
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  pool->threads[1] = 0;
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

int main()
{
  struct pool *pool = malloc(sizeof(struct pool));
  if(!pool)
    return 0;
  pthread_mutex_init(&pool->lock, 0);
  for(int i = 0; i < 2; i++)
    pthread_create(&pool->threads[i], 0, worker, pool);
  return 0;
}
