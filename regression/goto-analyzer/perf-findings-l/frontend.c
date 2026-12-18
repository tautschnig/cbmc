#include <stdio.h>
#include <stdlib.h>

// PostgreSQL's frontend memory functions: palloc is malloc
void *pg_malloc_internal(size_t size, int flags)
{
  return malloc(size);
}

void *palloc(size_t size)
{
  return pg_malloc_internal(size, 0);
}

// 136 bytes: in an AllocSet 264, but malloc takes 144
struct tuple
{
  struct tuple *next;
  long values[16];
};

struct tuple *tuples;

void read_tuples(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct tuple *t = palloc(sizeof(struct tuple));
    t->next = tuples;
    tuples = t;
  }
}

int main(void)
{
  read_tuples(stdin);
  return 0;
}
