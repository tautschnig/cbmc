// Sizes that grow by a variable amount: F7 drops them by default (a byte
// count or a cursor, not a number of items); --perf-recall reports them with
// low confidence.

#include <stdlib.h>
#include <string.h>

struct text
{
  char *data;
  unsigned long len;
};

// glib's g_string_replace (before e8517e7): each replacement searches the
// string from the start and appends a piece of variable length.
static long find_char(const struct text *t, char c)
{
  for(unsigned long i = 0; i < t->len; ++i)
    if(t->data[i] == c)
      return (long)i;
  return -1;
}

static void append(struct text *t, const char *piece, unsigned long n)
{
  memcpy(t->data + t->len, piece, n);
  t->len += n;
}

void replace_all(struct text *t, const char **p, unsigned long *lens, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(find_char(t, p[i][0]) < 0)
      append(t, p[i], lens[i]);
  }
}

// Negative: growth by a constant is a finding of the default mode.
struct set
{
  int *items;
  unsigned long count;
};

static int contains(const struct set *s, int x)
{
  for(unsigned long i = 0; i < s->count; ++i)
    if(s->items[i] == x)
      return 1;
  return 0;
}

static void add(struct set *s, int x)
{
  s->items[s->count] = x;
  s->count++;
}

void add_all(struct set *s, const int *xs, int n)
{
  for(int i = 0; i < n; ++i)
    if(!contains(s, xs[i]))
      add(s, xs[i]);
}
