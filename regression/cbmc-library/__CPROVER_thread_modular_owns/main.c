#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

// a pool that the program allocates and gives to its thread, whose mutex
// is a field of its own
struct pool
{
  pthread_mutex_t lock;
  int size;
  int count;
};

void *worker(void *arg)
{
  struct pool *pool = (struct pool *)arg;
  pthread_mutex_lock(&pool->lock);
  // the mutex of the pool protects count; the threads only read size
  if(pool->count < pool->size)
    pool->count++;
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

int main()
{
  struct pool *pool = malloc(sizeof(struct pool));
  if(!pool)
    return 0;
  pthread_mutex_init(&pool->lock, 0);
  pool->size = 4;
  pool->count = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, pool);
  pthread_mutex_lock(&pool->lock);
  if(pool->count < pool->size)
    pool->count++;
  // the lock invariant (inferred: 0 <= count <= size) holds here
  assert(pool->count <= pool->size);
  pthread_mutex_unlock(&pool->lock);
  pthread_join(t, 0);
  return 0;
}
