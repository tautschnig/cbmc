// main holds m (locked before creating A) and never unlocks it; A
// re-initialises m and creates B, which locks m while main is in its
// critical section.
#include <pthread.h>
pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int x;
void *b(void *a)
{
  pthread_mutex_lock(&m);
  x = 2;
  pthread_mutex_unlock(&m);
  return 0;
}
void *fa(void *a)
{
  pthread_t t;
  pthread_mutex_init(&m, 0);
  pthread_create(&t, 0, b, 0);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_mutex_lock(&m);
  pthread_create(&t, 0, fa, 0);
  x = 1;
  return 0;
}
