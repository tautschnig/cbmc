#include <string.h>

// A set kept as an unsorted array: adding searches all items first.
struct set
{
  const char *items[100000];
  unsigned long n;
};

static void set_add(struct set *s, const char *x)
{
  for(unsigned long i = 0; i < s->n; i++)
  {
    if(strcmp(s->items[i], x) == 0)
      return;
  }
  s->items[s->n++] = x;
}

// Exported: its parameters are input from the library's clients.
void set_build(struct set *s, const char **v, int n)
{
  for(int i = 0; i < n; i++)
    set_add(s, v[i]);
}

// Hidden: only callable from within the library, which never calls it, so
// the size is not known.
__attribute__((visibility("hidden"))) void
set_build_internal(struct set *s, const char **v, int n)
{
  for(int i = 0; i < n; i++)
    set_add(s, v[i]);
}
