#include <assert.h>
#include <pthread.h>

// As thread-modular-progress1, but the threads increment a field of a
// global struct through a pointer to it, in a function of their own.
struct counter
{
  int data;
};

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
struct counter c;

void add1(struct counter *p)
{
  p->data += 1;
}

void add5(struct counter *p)
{
  p->data += 5;
}

void *inc1(void *arg)
{
  pthread_mutex_lock(&m);
  add1(&c);
  pthread_mutex_unlock(&m);
  return 0;
}

void *inc5(void *arg)
{
  pthread_mutex_lock(&m);
  add5(&c);
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  c.data = 10;
  pthread_t t1, t2;
  pthread_create(&t1, 0, inc1, 0);
  pthread_create(&t2, 0, inc5, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  assert(c.data == 16);
  return 0;
}
