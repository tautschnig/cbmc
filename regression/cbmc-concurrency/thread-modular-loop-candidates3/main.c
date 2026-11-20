#include <assert.h>
#include <pthread.h>

int a = 1;
int b = 2;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

// The lock invariant a != b (inferred, and kept by Houdini, as the threads'
// loops have it as a clause of their invariants) proves the assertion with
// --unwinding-assertions: a proof for all unwindings.
void *swap(void *arg)
{
  for(;;)
  {
    pthread_mutex_lock(&m);
    int t = a;
    a = b;
    b = t;
    pthread_mutex_unlock(&m);
  }
}

void *check(void *arg)
{
  for(;;)
  {
    pthread_mutex_lock(&m);
    assert(a != b);
    pthread_mutex_unlock(&m);
  }
}

int main()
{
  pthread_t t;
  pthread_create(&t, 0, check, 0);
  while(1)
    pthread_create(&t, 0, swap, 0);
}
