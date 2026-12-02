#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;
int state;
unsigned top;

void *thr(void *arg)
{
  pthread_mutex_lock(&m2);
  if(state == 0)
  {
    top = 0;
    state = 1;
  }
  pthread_mutex_unlock(&m2);
  pthread_mutex_lock(&m);
  top = top + 1;
  pthread_mutex_unlock(&m);
  return 0;
}

int main()
{
  state = 1;
  // (main sees the gate open)
  if(state != 1)
    return 0;
  // and closes it again before the threads start
  state = 0;
  pthread_t t;
  pthread_create(&t, 0, thr, 0);
  pthread_create(&t, 0, thr, 0);
  // races with the thread that initialises top
  pthread_mutex_lock(&m);
  top = 2;
  pthread_mutex_unlock(&m);
  return 0;
}
