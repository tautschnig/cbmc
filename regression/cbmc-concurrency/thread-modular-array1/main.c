#include <assert.h>
#include <pthread.h>

// A stack of small values: the producer pushes values below 4, the
// consumer pops them, under one mutex. The consumer's check needs the
// invariant of the stack's elements, "every element of items <= 4".
#define SIZE 3

pthread_mutex_t m;
int top;
unsigned items[SIZE];

unsigned nondet_unsigned(void);

void push(unsigned *stack, unsigned x)
{
  if(top < SIZE)
  {
    stack[top] = x;
    top++;
  }
}

unsigned pop(unsigned *stack)
{
  top--;
  return stack[top];
}

void *producer(void *arg)
{
  for(int i = 0; i < SIZE; i++)
  {
    pthread_mutex_lock(&m);
    unsigned value = nondet_unsigned();
    __CPROVER_assume(value < 4);
    push(items, value);
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void *consumer(void *arg)
{
  for(int i = 0; i < SIZE; i++)
  {
    pthread_mutex_lock(&m);
    if(top > 0)
    {
      unsigned value = pop(items);
      assert(value < 4);
    }
    pthread_mutex_unlock(&m);
  }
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
