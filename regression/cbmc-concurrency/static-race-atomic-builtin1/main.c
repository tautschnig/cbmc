// GCC's generic __atomic_load(ptr, ret, order) loads *ptr atomically and
// stores the value into *ret with an ordinary store. Both threads use one
// global `ret`: two unsynchronised plain writes. CBMC's instantiation puts
// the store into *ret inside its atomic section, so the analysis takes it
// as atomic.
#include <pthread.h>
long x = 5;
long ret;
void *f(void *a)
{
  __atomic_load(&x, &ret, __ATOMIC_SEQ_CST);
  return 0;
}
int main()
{
  pthread_t t;
  pthread_create(&t, 0, f, 0);
  __atomic_load(&x, &ret, __ATOMIC_SEQ_CST);
  pthread_join(t, 0);
  return 0;
}
