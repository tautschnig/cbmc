#include <pthread.h>
int data;
_Atomic int ready;
void *producer(void *arg)
{
  data = 42;
  ready = 1;
  return 0;
}
void *consumer(void *arg)
{
  if(ready)
  {
    // ordered after the producer's write by the atomic flag: no race
    int v = data;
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
