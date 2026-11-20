#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

struct node
{
  int value;
  struct node *next;
};

struct node *shared;

void *own_list(void *arg)
{
  // the thread's own objects: allocated by it
  struct node *head = malloc(sizeof(struct node));
  if(!head)
    return 0;
  head->value = 1;
  head->next = 0;
  assert(head->value == 1);
  free(head);
  return 0;
}

void *use_shared(void *arg)
{
  // an object that main allocated: not the thread's
  struct node *n = shared;
  if(n)
    n->value = 2;
  return 0;
}

int main()
{
  shared = malloc(sizeof(struct node));
  pthread_t t1, t2;
  pthread_create(&t1, 0, own_list, 0);
  pthread_create(&t2, 0, use_shared, 0);
  return 0;
}
