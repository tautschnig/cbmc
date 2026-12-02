#include <pthread.h>
#include <stdlib.h>

struct job
{
  _Atomic int done;
  int id;
};
struct job *shared;

void *worker(void *arg)
{
  shared->done = 1;
  return 0;
}

void *copier(void *arg)
{
  // reads the struct as a whole, through a pointer: no atomic access of its
  // atomic member
  struct job copy = *shared;
  return 0;
}

int main()
{
  shared = malloc(sizeof(struct job));
  if(!shared)
    return 0;
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, worker, 0);
  pthread_create(&t2, 0, worker, 0);
  pthread_create(&t3, 0, copier, 0);
  return 0;
}
