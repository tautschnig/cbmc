#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

struct shared
{
  pthread_mutex_t m;
  pthread_cond_t c;
  int ready;
};

void *worker(void *arg)
{
  struct shared *s = arg;
  for(;;)
  {
    pthread_mutex_lock(&s->m);
    while(!s->ready)
      pthread_cond_wait(&s->c, &s->m);
    pthread_mutex_unlock(&s->m);
  }
  return 0;
}

int main()
{
  struct shared *s = malloc(sizeof(struct shared));
  if(!s)
    return 0;
  pthread_mutex_init(&s->m, 0);
  pthread_cond_init(&s->c, 0);
  s->ready = 0;
  pthread_t t;
  pthread_create(&t, 0, worker, s);
  pthread_create(&t, 0, worker, s);
  pthread_mutex_lock(&s->m);
  s->ready = 1;
  pthread_cond_broadcast(&s->c);
  pthread_mutex_unlock(&s->m);
  return 0;
}
