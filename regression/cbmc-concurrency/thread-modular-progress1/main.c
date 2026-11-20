#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int data;

void *inc1(void *arg)
{
  pthread_mutex_lock(&m);
  data += 1;
  pthread_mutex_unlock(&m);
  return 0;
}

void *inc5(void *arg)
{
  pthread_mutex_lock(&m);
  data += 5;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  data = 10;
  pthread_t t1, t2;
  pthread_create(&t1, 0, inc1, 0);
  pthread_create(&t2, 0, inc5, 0);
  pthread_join(t1, 0);
  pthread_join(t2, 0);
  // data == 10 + 1*count1 + 5*count2 (the lock invariant), and each
  // thread, given back by pthread_join, made its increment once
  assert(data == 16);
  return 0;
}
