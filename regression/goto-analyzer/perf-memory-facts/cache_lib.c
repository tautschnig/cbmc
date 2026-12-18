#include "cache.h"

#include <stdlib.h>

// capped: nothing is added once the cache holds max items
void cache_add(struct cache *c, struct item *it)
{
  if(c->count >= c->max)
    return;
  it->next = c->items;
  c->items = it;
  c->count++;
}

// removal through a local pointer to the link
void cache_remove(struct cache *c, struct item *it)
{
  struct item **p = &c->items;
  while(*p != NULL && *p != it)
    p = &(*p)->next;
  if(*p != NULL)
  {
    *p = it->next;
    c->count--;
  }
}

void cache_destroy(struct cache *c)
{
  struct item *i = c->items;
  while(i != NULL)
  {
    struct item *n = i->next;
    free(i);
    i = n;
  }
  c->items = NULL;
  free(c);
}

struct item *item_new(void *data)
{
  struct item *i = malloc(sizeof(struct item));
  i->data = data;
  i->next = NULL;
  return i;
}
