#include <stdlib.h>
#include <string.h>

struct big
{
  long x;
  int *y[1000];
};

int g;

int main()
{
  unsigned n, i, j;
  __CPROVER_assume(n > 1 && n < 5 && i < n && j < n);
  struct big *a = malloc(n * sizeof(struct big));
  __CPROVER_assume(a != 0);
  struct big zero = {0};
  for(unsigned k = 0; k < n && k < 4; ++k)
    a[k] = zero;

  // a member of an element
  a[i].y[30] = &g;
  a[i].x = 7;
  __CPROVER_assert(a[i].y[30] == &g, "written element");
  __CPROVER_assert(i == j || a[j].y[30] == 0, "other elements keep theirs");
  __CPROVER_assert(a[j].y[30] == 0, "fails: j may be i");

  // whole elements
  struct big b = a[i];
  __CPROVER_assert(b.x == 7 && b.y[30] == &g, "copy of an element");
  a[j] = b;
  __CPROVER_assert(a[j].x == 7, "element written whole");

  // through pointers and bytes
  long *px = &a[i].x;
  *px = 9;
  __CPROVER_assert(a[i].x == 9, "member through a pointer");
  return 0;
}
