#include <assert.h>
#include <pthread.h>

pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int balance;
int counter;

_Bool balance_invariant(void)
{
  return balance >= 0;
}

void *withdraw(void *arg)
{
  pthread_mutex_lock(&m);
  balance -= 5;
  pthread_mutex_unlock(&m);
  counter++;
  return 0;
}

int main()
{
  __CPROVER_lock_invariant(&m, balance_invariant, &balance, sizeof(balance));
  pthread_t t1;
  pthread_create(&t1, 0, withdraw, 0);
  int b = balance;
  pthread_join(t1, 0);
  assert(counter == 1);
  return 0;
}
