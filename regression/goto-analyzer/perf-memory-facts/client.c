#include "cache.h"

#include <stdio.h>
#include <stdlib.h>

struct cache *the_cache;

int main(void)
{
  char line[128];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    struct item *it = malloc(sizeof(struct item));
    it->data = NULL;
    cache_add(the_cache, it);
    if(line[0] == '-')
      cache_remove(the_cache, it);
  }
  return 0;
}
