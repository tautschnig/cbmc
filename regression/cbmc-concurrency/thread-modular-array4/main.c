#include <assert.h>
#include <pthread.h>

// A queue in a struct that the producer fills through a pointer to it,
// while it keeps a copy of each value in another array, under one mutex
// (as SV-COMP's queue_ok): the consumer relies on "every element of
// queue.element == the element of stored at its index".
#define SIZE 3

typedef struct
{
  int element[SIZE];
  int tail;
} queuet;

pthread_mutex_t m;
queuet queue;
int stored[SIZE];
_Bool filled;

int nondet_int(void);

void enqueue(queuet *q, int x)
{
  q->element[q->tail] = x;
  q->tail++;
}

void *producer(void *arg)
{
  pthread_mutex_lock(&m);
  if(!filled)
  {
    for(int i = 0; i < SIZE; i++)
    {
      int value = nondet_int();
      enqueue(&queue, value);
      stored[i] = value;
    }
    filled = 1;
  }
  pthread_mutex_unlock(&m);
  return 0;
}

void *consumer(void *arg)
{
  pthread_mutex_lock(&m);
  for(int j = 0; j < SIZE; j++)
    assert(queue.element[j] == stored[j]);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  pthread_t p, c;
  pthread_mutex_init(&m, 0);
  pthread_create(&p, 0, producer, 0);
  pthread_create(&c, 0, consumer, 0);
  return 0;
}
