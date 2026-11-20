#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;

// pthread_exit records the thread's exit in the pthread model's state
// (__CPROVER_threads_exited, of no definite size), which DFCC must treat as
// the model's, not the program's.
void *thr(void *arg)
{
  pthread_mutex_lock(&m);
  x = 1;
  pthread_mutex_unlock(&m);
  pthread_exit(0);
}

int main()
{
  pthread_t t;
  while(1)
  {
    pthread_create(&t, 0, thr, 0);
    pthread_mutex_lock(&m);
    assert(x == 0 || x == 1);
    pthread_mutex_unlock(&m);
  }
}
