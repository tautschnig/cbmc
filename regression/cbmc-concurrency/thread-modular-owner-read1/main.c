#include <pthread.h>
#include <stdlib.h>

struct node
{
  int value;
};

struct node *shared;

void *reader(void *arg)
{
  // reads what main writes meanwhile: a race
  struct node *n = shared;
  int v = n->value;
  (void)v;
  return 0;
}

int main()
{
  shared = malloc(sizeof(struct node));
  if(!shared)
    return 0;
  shared->value = 1;
  pthread_t t;
  pthread_create(&t, 0, reader, 0);
  shared->value = 2;
  return 0;
}
