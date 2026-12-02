#include <pthread.h>
#include <stdlib.h>

struct job
{
  _Atomic int done;
  int id;
};

void *worker(void *arg)
{
  struct job *j = arg;
  j->done = 1;
  j->id = 2;
  return 0;
}

int main()
{
  struct job *j = malloc(sizeof(struct job));
  if(!j)
    return 0;
  j->id = 1;
  j->done = 0;
  pthread_t t1, t2;
  pthread_create(&t1, 0, worker, j);
  pthread_create(&t2, 0, worker, j);
  return 0;
}
