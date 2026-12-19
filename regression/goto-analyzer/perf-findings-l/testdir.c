#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testbed/testcms.c"

// the same struct shape outside a test directory is counted
struct block
{
  int keep_size;
  void *who_allocated;
  int dont_check;
  double alignment;
};

struct block *last;

int main(void)
{
  char line[4096];
  while(fgets(line, sizeof(line), stdin) != NULL)
  {
    debug_malloc(strlen(line));
    struct block *b = malloc(sizeof(struct block));
    b->keep_size = strlen(line);
    b->who_allocated = last;
    last = b;
  }
  return 0;
}
