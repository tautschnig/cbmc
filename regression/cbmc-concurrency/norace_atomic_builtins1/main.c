#include <pthread.h>
#include <stdatomic.h>

_Atomic int counter;
atomic_int flag;
int plain_counter;

void *thread(void *arg)
{
  atomic_fetch_add(&counter, 1);
  atomic_store(&flag, 1);
  int v = atomic_load(&flag);
  int expected = 0;
  atomic_compare_exchange_strong(&counter, &expected, 2);
  atomic_exchange(&flag, 3);
  atomic_fetch_sub_explicit(&counter, 1, memory_order_relaxed);
  __atomic_fetch_add(&counter, 1, __ATOMIC_SEQ_CST);
  __atomic_store_n(&flag, 4, __ATOMIC_RELEASE);
  v = __atomic_load_n(&flag, __ATOMIC_ACQUIRE);
  // the builtins on an object that is not atomic
  __sync_fetch_and_add(&plain_counter, 1);
  __atomic_fetch_add(&plain_counter, 1, __ATOMIC_RELAXED);
  __sync_bool_compare_and_swap(&plain_counter, 2, 3);
  return 0;
}

int main()
{
  pthread_t t1, t2;
  pthread_create(&t1, 0, thread, 0);
  pthread_create(&t2, 0, thread, 0);
  return 0;
}
