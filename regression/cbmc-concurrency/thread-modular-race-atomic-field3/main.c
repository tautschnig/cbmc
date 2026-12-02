#include <pthread.h>
#include <stdlib.h>

// as field2, but the threads also write the plain field id: a race
struct job
{
  _Atomic int done;
  int id;
};

void *thr(void *arg)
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
  pthread_t t;
  while(__VERIFIER_nondet_int())
    pthread_create(&t, 0, thr, j);
  return 0;
}
