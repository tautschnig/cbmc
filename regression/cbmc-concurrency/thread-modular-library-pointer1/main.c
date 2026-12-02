#include <assert.h>
#include <pthread.h>
#include <string.h>
int g[4] = {1, 1, 1, 1};
void *writer(void *arg)
{
  int *p = g;
  memset(p, 0, sizeof(g));
  return 0;
}
void *reader(void *arg)
{
  // the writer may have cleared g
  assert(g[0] == 1);
  return 0;
}
int main()
{
  pthread_t a, b;
  pthread_create(&a, 0, writer, 0);
  pthread_create(&b, 0, reader, 0);
  return 0;
}
