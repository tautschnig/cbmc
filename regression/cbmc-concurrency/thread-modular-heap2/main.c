#include <pthread.h>
#include <stdlib.h>

// a pool's queue of jobs: the worker calls the job's function, which is
// one that main adds (the elements between head and head + count)
struct job
{
  void (*function)(void *);
  void *argument;
};

struct pool
{
  pthread_mutex_t lock;
  struct job *queue;
  int size;
  int head;
  int tail;
  int count;
};

int runs;

void work(void *argument)
{
  (void)argument;
}

void *worker(void *arg)
{
  struct pool *pool = arg;
  pthread_mutex_lock(&pool->lock);
  if(pool->count > 0)
  {
    struct job job = pool->queue[pool->head];
    pool->head = (pool->head + 1) % pool->size;
    pool->count--;
    pthread_mutex_unlock(&pool->lock);
    job.function(job.argument);
    return 0;
  }
  pthread_mutex_unlock(&pool->lock);
  return 0;
}

int main()
{
  struct pool *pool = malloc(sizeof(struct pool));
  if(!pool)
    return 0;
  pool->size = 4;
  pool->queue = malloc(4 * sizeof(struct job));
  if(!pool->queue)
    return 0;
  pool->head = 0;
  pool->tail = 0;
  pool->count = 0;
  pthread_mutex_init(&pool->lock, 0);
  pthread_t t;
  pthread_create(&t, 0, worker, pool);
  pthread_mutex_lock(&pool->lock);
  if(pool->count < pool->size)
  {
    pool->queue[pool->tail].function = work;
    pool->queue[pool->tail].argument = 0;
    pool->tail = (pool->tail + 1) % pool->size;
    pool->count++;
  }
  pthread_mutex_unlock(&pool->lock);
  pthread_join(t, 0);
  return 0;
}
