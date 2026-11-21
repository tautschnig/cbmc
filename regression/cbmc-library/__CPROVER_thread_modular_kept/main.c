#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t m2 = PTHREAD_MUTEX_INITIALIZER;
int state = 0;
int top = 0;

void *thr(void *arg)
{
  pthread_mutex_lock(&m2);
  if(state == 0)
  {
    // top becomes 0 only while state is 0, under m2
    pthread_mutex_lock(&m);
    top = 0;
    pthread_mutex_unlock(&m);
    state = 1;
  }
  pthread_mutex_unlock(&m2);
  while(1)
  {
    pthread_mutex_lock(&m);
    top = 1;
    pthread_mutex_unlock(&m);
    pthread_mutex_lock(&m);
    // once state is 1, top never becomes 0 again
    assert(top != 0);
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t t;
  while(1)
    pthread_create(&t, 0, thr, 0);
}
