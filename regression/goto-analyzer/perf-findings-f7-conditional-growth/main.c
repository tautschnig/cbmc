// Conditional growth: when a function grows a collection (on every call, only
// for a new key, or only under another condition).

#include <stdlib.h>
#include <string.h>

struct node
{
  const char *name;
  struct node *next;
};

// Global, grown on every call that returns (binutils' objcopy redefinition
// list before 0f65a5d: a duplicate is fatal).
static struct node *redefines;

static void redefine_append(const char *name)
{
  struct node **p;
  struct node *n;
  for(p = &redefines; (n = *p) != NULL; p = &n->next)
    if(strcmp(name, n->name) == 0)
      abort();
  n = malloc(sizeof(struct node));
  if(n == NULL)
    abort();
  n->name = name;
  n->next = NULL;
  *p = n;
}

void read_redefines(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
    redefine_append(names[i]);
}

// Global, grown only under a flag of another object (SQLite's blocked
// connections: a connection joins the list once, when it becomes blocked).
struct connection
{
  struct connection *blocking;
  struct connection *next_blocked;
  int id;
};

static struct connection *blocked_list;

static void add_blocked(struct connection *c)
{
  struct connection **pp;
  for(pp = &blocked_list; *pp && (*pp)->id < c->id; pp = &(*pp)->next_blocked)
    ;
  c->next_blocked = *pp;
  *pp = c;
}

static void connection_blocked(struct connection *c, struct connection *by)
{
  if(c->blocking == NULL)
  {
    c->blocking = by;
    add_blocked(c);
  }
}

int step(struct connection *c, struct connection *other, const int *rows, int n)
{
  int sum = 0;
  for(int i = 0; i < n; ++i)
  {
    if(rows[i] < 0)
      connection_blocked(c, other);
    sum += rows[i];
  }
  return sum;
}

// A cache keyed by a name (libarchive's charset conversions): a lookup,
// then an insertion of a new key.
struct cache
{
  struct node *entries;
};

static struct node *cache_find(struct cache *c, const char *name)
{
  for(struct node *n = c->entries; n != NULL; n = n->next)
    if(strcmp(n->name, name) == 0)
      return n;
  return NULL;
}

static void cache_add(struct cache *c, struct node *n)
{
  struct node **p = &c->entries;
  while(*p != NULL)
    p = &(*p)->next;
  *p = n;
}

static struct node *cache_get(struct cache *c, const char *name)
{
  struct node *n = cache_find(c, name);
  if(n != NULL)
    return n;
  n = malloc(sizeof(struct node));
  if(n == NULL)
    return NULL;
  n->name = name;
  n->next = NULL;
  cache_add(c, n);
  return n;
}

// The key is the same in every iteration: at most one growth.
int convert_all(struct cache *c, const char **texts, int n)
{
  int converted = 0;
  for(int i = 0; i < n; ++i)
    if(cache_get(c, "UTF-8") != NULL && texts[i] != NULL)
      ++converted;
  return converted;
}

// The key varies: one growth per distinct key, after a full search.
void intern_all(struct cache *c, const char **names, int n)
{
  for(int i = 0; i < n; ++i)
    cache_get(c, names[i]);
}

// The loop itself searches and adds only what it did not find (libxml2's
// namespace declarations of default attributes).
void declare_all(struct cache *c, struct node **nodes, int n)
{
  for(int i = 0; i < n; ++i)
    if(cache_find(c, nodes[i]->name) == NULL)
      cache_add(c, nodes[i]);
}

void declare_one(struct cache *c, struct node **nodes, int n)
{
  for(int i = 0; i < n; ++i)
    if(cache_find(c, "default") == NULL)
      cache_add(c, nodes[i]);
}

// A global table of names (interning): a new key, and nothing else.
static struct node *symbols;

static struct node *intern(const char *name)
{
  for(struct node *n = symbols; n != NULL; n = n->next)
    if(strcmp(n->name, name) == 0)
      return n;
  struct node *added = malloc(sizeof(struct node));
  if(added == NULL)
    abort();
  added->name = name;
  added->next = symbols;
  symbols = added;
  return added;
}

void intern_names(const char **names, int n)
{
  for(int i = 0; i < n; ++i)
    intern(names[i]);
}

// A global cache keyed by name that is shared only if a flag is set (SQLite's
// shared-cache list): a new key and another condition.
struct shared
{
  const char *name;
  struct shared *next;
};

static struct shared *shared_list;

static struct shared *open_shared(const char *name, int sharable)
{
  for(struct shared *s = shared_list; s != NULL; s = s->next)
    if(strcmp(s->name, name) == 0)
      return s;
  struct shared *added = malloc(sizeof(struct shared));
  if(added == NULL)
    return NULL;
  added->name = name;
  if(sharable)
  {
    added->next = shared_list;
    shared_list = added;
  }
  return added;
}

void open_all(const char **names, int n, int sharable)
{
  for(int i = 0; i < n; ++i)
    open_shared(names[i], sharable);
}

// The key is read from a struct that the loop refills (curl's pollset per
// transfer, CU1): a new key in every iteration, although the pointer is the
// same.
struct pollset
{
  int fds[4];
  int n;
};

struct fdset
{
  int *fds;
  unsigned long n;
};

static void fdset_add(struct fdset *s, int fd)
{
  for(unsigned long i = 0; i < s->n; ++i)
    if(s->fds[i] == fd)
      return;
  s->fds[s->n++] = fd;
}

static void fdset_add_all(struct fdset *s, const struct pollset *ps)
{
  for(int i = 0; i < ps->n; ++i)
    fdset_add(s, ps->fds[i]);
}

void fill_pollset(struct pollset *ps, int k);

void wait_all(struct fdset *s, int n)
{
  struct pollset ps;
  for(int k = 0; k < n; ++k)
  {
    fill_pollset(&ps, k);
    fdset_add_all(s, &ps);
  }
}

// The first item and the others on two branches (libxml2's xmlNewNs): a
// duplicate check of the others, then an append at the end.
struct element
{
  struct node *ns;
};

static struct node *new_ns(struct element *e, const char *prefix)
{
  struct node *cur = malloc(sizeof(struct node));
  if(cur == NULL)
    return NULL;
  cur->name = prefix;
  cur->next = NULL;
  if(e->ns == NULL)
    e->ns = cur;
  else
  {
    struct node *prev = e->ns;
    if(strcmp(prev->name, prefix) == 0)
    {
      free(cur);
      return NULL;
    }
    while(prev->next != NULL)
    {
      prev = prev->next;
      if(strcmp(prev->name, prefix) == 0)
      {
        free(cur);
        return NULL;
      }
    }
    prev->next = cur;
  }
  return cur;
}

void declare_prefixes(struct element *e, const char **prefixes, int n)
{
  for(int i = 0; i < n; ++i)
    new_ns(e, prefixes[i]);
}

void declare_xml(struct element *e, int n)
{
  for(int i = 0; i < n; ++i)
    new_ns(e, "xml");
}
