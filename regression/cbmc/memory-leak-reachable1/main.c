#include <stdlib.h>

char *g;
struct s
{
  int *p;
} gs;

int main()
{
  // still reachable at the end: no leak
  g = malloc(1);
  gs.p = malloc(sizeof(int));
  // no longer reachable: a leak
  char *l = malloc(1);
  return 0;
}
