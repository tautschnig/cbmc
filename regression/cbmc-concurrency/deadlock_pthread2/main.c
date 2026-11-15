#include <pthread.h>

pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
pthread_spinlock_t spin; // zero: unlocked

void *thread(void *arg)
{
  pthread_spin_lock(&spin);
  // waits for main to release the read lock, which it does not
  pthread_rwlock_wrlock(&rw);
  return 0;
}

int main()
{
  pthread_t t;
  pthread_rwlock_rdlock(&rw);
  pthread_create(&t, 0, thread, 0);
#ifdef RELEASE
  pthread_rwlock_unlock(&rw);
#endif
  pthread_join(t, 0);
  return 0;
}
