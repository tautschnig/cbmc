#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

struct node
{
  int x;
};
struct node *shared;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *producer(void *arg)
{
  struct node *n = malloc(sizeof(struct node));
  if(!n)
    return 0;
  n->x = 0;
  pthread_mutex_lock(&m);
  shared = n;
  pthread_mutex_unlock(&m);
  // published: this write races with the consumer's read
  n->x = 1;
  return 0;
}

void *consumer(void *arg)
{
  pthread_mutex_lock(&m);
  struct node *n = shared;
  pthread_mutex_unlock(&m);
  if(n)
  {
    int v = n->x;
    assert(v == 0 || v == 1);
  }
  return 0;
}

int main()
{
  pthread_t p, c;
  pthread_create(&p, 0, producer, 0);
  pthread_create(&c, 0, consumer, 0);
  return 0;
}
