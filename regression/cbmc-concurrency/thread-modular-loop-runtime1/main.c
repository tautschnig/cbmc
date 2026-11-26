#include <pthread.h>
#include <stdlib.h>

struct pool
{
  pthread_mutex_t m;
  pthread_cond_t c;
  unsigned long head;
  unsigned long size;
  int empty;
};

void *worker(void *arg)
{
  struct pool *p = arg;
  for(;;)
  {
    pthread_mutex_lock(&p->m);
    while(p->empty)
      pthread_cond_wait(&p->c, &p->m);
    p->head = (p->head + 1) % p->size;
    pthread_mutex_unlock(&p->m);
  }
  return 0;
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  pthread_cond_init(&p->c, 0);
  p->head = 0;
  p->size = 2;
  p->empty = 1;
  pthread_t t;
  pthread_create(&t, 0, worker, p);
  pthread_create(&t, 0, worker, p);
  pthread_mutex_lock(&p->m);
  p->empty = 0;
  pthread_cond_signal(&p->c);
  pthread_mutex_unlock(&p->m);
  return 0;
}
