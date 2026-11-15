#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

int main()
{
  pthread_mutex_lock(&m);
  // a mutex of the default type is not recursive
  pthread_mutex_lock(&m);
  return 0;
}
