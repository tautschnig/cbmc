#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

char *v;
char a, b;

void *set(void *arg)
{
  __CPROVER_atomic_begin();
  *v = 'X';
  __CPROVER_atomic_end();
  return 0;
}

int main()
{
  pthread_t t1;
  v = &a;
  pthread_create(&t1, 0, set, 0);
  // main writes v while its thread may run: the thread may see either value
  __CPROVER_atomic_begin();
  v = &b;
  __CPROVER_atomic_end();
  pthread_join(t1, 0);
  assert(a == 'X');
  return 0;
}
