#include <pthread.h>

int x;

void *thread(void *arg)
{
  // an atomic lvalue, as in data_race_atomic_cast1, but no type that the
  // program declares is atomic
  *(_Atomic int *)&x = 1;
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
