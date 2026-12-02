// free as a start routine (incompatible function type, undefined in C):
// t frees the object that main writes concurrently.
#include <pthread.h>
#include <stdlib.h>
int *p;
int main(void)
{
  p = malloc(sizeof(int));
  pthread_t h;
  pthread_create(&h, 0, (void *(*)(void *))free, p);
  if(p)
    *p = 1;
  return 0;
}
