#include <assert.h>
#include <pthread.h>

// two threads raise each other's variable past their own (as SV-COMP's
// triangular), five times each: i and j stay at most 6 (their largest
// initial value) plus the number of the steps that ran, which reaches 16
int i = 3, j = 6;
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

void *t1(void *arg)
{
  for(int k = 0; k < 5; k++)
  {
    pthread_mutex_lock(&m);
    i = j + 1;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void *t2(void *arg)
{
  for(int k = 0; k < 5; k++)
  {
    pthread_mutex_lock(&m);
    j = i + 1;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, t1, 0);
  pthread_create(&b, 0, t2, 0);
  pthread_mutex_lock(&m);
  assert(i <= 15 && j <= 15);
  pthread_mutex_unlock(&m);
  return 0;
}
