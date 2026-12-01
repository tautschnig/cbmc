#include <string.h>

// F6: a linear search of a collection in every iteration of a loop.
struct att
{
  void *id;
  int is_cdata;
};

struct element
{
  int n_defaults;
  struct att *defaults;
};

// Positive: each attribute searches the element's default attributes (as
// expat's storeAtts, the bound copied to a local before the loop).
int count_cdata(struct element *e, void **ids, int n)
{
  const int m = e->n_defaults;
  int count = 0;
  for(int i = 0; i < n; i++)
  {
    int cdata = 1;
    for(int j = 0; j < m; j++)
    {
      if(ids[i] == e->defaults[j].id)
      {
        cdata = e->defaults[j].is_cdata;
        break;
      }
    }
    count += cdata;
  }
  return count;
}

struct section
{
  struct section *next;
};

struct symbol
{
  int scn;
};

// Positive: each section selects its symbols from all of them (as
// binutils' handle_debugs_section).
void sections_of(
  struct section *sections,
  struct symbol *symbols,
  struct section **owner,
  unsigned count)
{
  int num = 1;
  for(struct section *s = sections; s; s = s->next)
  {
    for(unsigned i = 0; i < count; i++)
    {
      if(symbols[i].scn == num)
        owner[i] = s;
    }
    num++;
  }
}

struct watch
{
  struct watch *next;
  int wd;
};

struct watches
{
  struct watch *head;
};

int next_event(void);
void handle(struct watch *w);

// Positive: each event searches the list of watches from its head (as
// coreutils' tail_forever_inotify).
void events(struct watches *ws)
{
  int wd;
  while((wd = next_event()) >= 0)
  {
    struct watch *w;
    for(w = ws->head; w; w = w->next)
    {
      if(w->wd == wd)
        break;
    }
    if(w)
      handle(w);
  }
}

// Positive: a duplicate check of the items before the current one.
int first_duplicate(const int *a, int n)
{
  for(int i = 0; i < n; i++)
  {
    for(int j = 0; j < i; j++)
    {
      if(a[j] == a[i])
        return i;
    }
  }
  return -1;
}

struct node
{
  struct node *next;
  int key;
};

struct list
{
  struct node *head;
};

static struct node *find(struct list *l, int key)
{
  for(struct node *p = l->head; p; p = p->next)
    if(p->key == key)
      return p;
  return 0;
}

// Positive: a call that searches the list, with a key that varies.
int count_known(struct list *l, const int *keys, int n)
{
  int known = 0;
  for(int i = 0; i < n; i++)
    if(find(l, keys[i]))
      known++;
  return known;
}

// Positive: the bound only decreases (a match is removed, as in libxml2's
// xmlSchemaBubbleIDCNodeTables).
int remove_matches(int *parent, int nparent, const int *child, int nchild)
{
  int old = nparent;
  for(int i = 0; i < nchild; i++)
  {
    int j = 0;
    while(j < old)
    {
      if(parent[j] == child[i])
        break;
      j++;
    }
    if(j != old)
    {
      old--;
      parent[j] = parent[old];
    }
  }
  return old;
}

// Negative: the inner loop searches a table of constant size.
int count_small(const int *table, const int *values, int n)
{
  int c = 0;
  for(int i = 0; i < n; i++)
  {
    for(int j = 0; j < 8; j++)
    {
      if(table[j] == values[i])
      {
        c++;
        break;
      }
    }
  }
  return c;
}

// Negative: nested loops that do not compare items with a key.
long sum_matrix(const long *m, int rows, int cols)
{
  long s = 0;
  for(int i = 0; i < rows; i++)
    for(int j = 0; j < cols; j++)
      s += m[i * cols + j];
  return s;
}

// Negative: a triangular loop that counts, without stopping at a match.
int count_pairs(const int *a, int n)
{
  int pairs = 0;
  for(int i = 0; i < n; i++)
    for(int j = 0; j < i; j++)
      if(a[j] == a[i])
        pairs++;
  return pairs;
}

struct bucket
{
  struct node *head;
};

// Negative: each iteration walks a different list.
int count_in_buckets(struct bucket *buckets, int n, int key)
{
  int c = 0;
  for(int i = 0; i < n; i++)
  {
    for(struct node *p = buckets[i].head; p; p = p->next)
    {
      if(p->key == key)
      {
        c++;
        break;
      }
    }
  }
  return c;
}

// Negative: string comparisons by a library function.
int count_named(const char **names, int n, const char **other)
{
  int c = 0;
  for(int i = 0; i < n; i++)
    if(strcmp(names[i], other[i]) == 0)
      c++;
  return c;
}

int main(void)
{
  return 0;
}
