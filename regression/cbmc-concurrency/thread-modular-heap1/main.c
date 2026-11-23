#include <pthread.h>
#include <stdlib.h>

// a queue that main allocates and gives to its thread: its mutex protects
// head and count, and the items that its (read-only) pointer points to
struct queue
{
  pthread_mutex_t lock;
  int *items;
  int size;
  int head;
  int count;
};

void *consumer(void *arg)
{
  struct queue *q = arg;
  pthread_mutex_lock(&q->lock);
  if(q->count > 0)
  {
    int item = q->items[q->head];
    (void)item;
    q->head = (q->head + 1) % q->size;
    q->count--;
  }
  pthread_mutex_unlock(&q->lock);
  return 0;
}

int main()
{
  struct queue *q = malloc(sizeof(struct queue));
  if(!q)
    return 0;
  q->size = 4;
  q->items = malloc(4 * sizeof(int));
  if(!q->items)
    return 0;
  q->head = 0;
  q->count = 0;
  pthread_mutex_init(&q->lock, 0);
  pthread_t t;
  pthread_create(&t, 0, consumer, q);
  pthread_mutex_lock(&q->lock);
  if(q->count < q->size)
  {
    q->items[(q->head + q->count) % q->size] = 1;
    q->count++;
  }
  pthread_mutex_unlock(&q->lock);
  pthread_join(t, 0);
  return 0;
}
