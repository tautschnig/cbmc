#include <stdlib.h>

int read_item(void);

int *collect(int *count)
{
  int *items = NULL;
  int n = 0;
  int item;
  while((item = read_item()) >= 0)
  {
    int *bigger = realloc(items, (n + 1) * sizeof(int));
    if(!bigger)
      break;
    items = bigger;
    items[n++] = item;
  }
  *count = n;
  return items;
}
