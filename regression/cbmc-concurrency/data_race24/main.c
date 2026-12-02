#include <pthread.h>

struct pair
{
  int x;
  int y;
};
_Atomic struct pair shared;

void *atomic_writer(void *arg)
{
  struct pair p = {1, 2};
  shared = p;
  return 0;
}

void *plain_writer(void *arg)
{
  // a member through a pointer to struct pair, which is not atomic
  struct pair *plain = (struct pair *)&shared;
  plain->x = 3;
  return 0;
}

int main()
{
  pthread_t t1, t2, t3;
  pthread_create(&t1, 0, atomic_writer, 0);
  pthread_create(&t2, 0, atomic_writer, 0);
  pthread_create(&t3, 0, plain_writer, 0);
  return 0;
}
