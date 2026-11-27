#include <pthread.h>
#include <stdlib.h>

struct pool
{
  pthread_mutex_t m;
  int flag;
  unsigned n;
  pthread_t threads[2];
};

void *worker(void *arg)
{
  struct pool *p = arg;
  pthread_mutex_lock(&p->m);
  p->flag = 1;
  pthread_mutex_unlock(&p->m);
  return 0;
}

void add(struct pool *p)
{
  pthread_mutex_lock(&p->m);
  p->flag = 0;
  pthread_mutex_unlock(&p->m);
}

int main()
{
  struct pool *p = malloc(sizeof(struct pool));
  if(!p)
    return 0;
  pthread_mutex_init(&p->m, 0);
  p->flag = 0;
  p->n = 0;
  // (the loop's counter is a field through a pointer)
  while(p->n < 2)
    pthread_create(&p->threads[p->n++], 0, worker, p);
  for(int i = 0; i < 3; i++)
    add(p);
  pthread_mutex_lock(&p->m);
  __CPROVER_assert(p->flag == 0 || p->flag == 1, "the flag is 0 or 1");
  pthread_mutex_unlock(&p->m);
  return 0;
}
