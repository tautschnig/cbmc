#include <pthread.h>
#include <stdlib.h>

// an object that the threads reach through a pointer, with an atomic
// field that they update without a lock
struct job
{
  _Atomic int done;
  int id;
};

void *thr(void *arg)
{
  struct job *j = arg;
  j->done = 1;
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
