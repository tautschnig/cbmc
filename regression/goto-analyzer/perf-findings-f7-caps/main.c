#include <string.h>

// A set kept as an unsorted array, searched before each addition.
struct set
{
  int items[200000];
  unsigned long n;
};

static int set_find(struct set *s, int x)
{
  for(unsigned long i = 0; i < s->n; ++i)
    if(s->items[i] == x)
      return 1;
  return 0;
}

// Capped at 64 items: small.
void set_add_small(struct set *s, int x)
{
  if(s->n >= 64)
    return;
  if(!set_find(s, x))
    s->items[s->n++] = x;
}

void fill_small(struct set *s, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    set_add_small(s, x[i]);
}

// Capped at 100000 items: still a large saving.
void set_add_big(struct set *s, int x)
{
  if(s->n >= 100000)
    return;
  if(!set_find(s, x))
    s->items[s->n++] = x;
}

void fill_big(struct set *s, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    set_add_big(s, x[i]);
}

// The check does not stop the growth (it makes room): no cap.
struct room_set
{
  int *items;
  unsigned long n;
  unsigned long room;
};

void room_make(struct room_set *s);

void room_add(struct room_set *s, int x)
{
  if(s->n >= s->room)
    room_make(s);
  for(unsigned long i = 0; i < s->n; ++i)
    if(s->items[i] == x)
      return;
  s->items[s->n++] = x;
}

void fill_room(struct room_set *s, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    room_add(s, x[i]);
}

// A configuration value with a default set at initialisation, compared with
// a counter that the loop increases before each growth.
struct config
{
  unsigned long max_items;
};

void config_init(struct config *c)
{
  c->max_items = 1000;
}

struct request
{
  struct set seen;
  unsigned long count;
};

void set_insert(struct set *s, int x)
{
  if(!set_find(s, x))
    s->items[s->n++] = x;
}

void read_items(struct request *r, struct config *c, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(r->count++ >= c->max_items)
      break;
    set_insert(&r->seen, x[i]);
  }
}

// A configuration value that the model never sets: a cap of unknown size.
struct options
{
  unsigned long limit;
};

void read_limited(struct request *r, struct options *o, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(r->count++ >= o->limit)
      break;
    set_insert(&r->seen, x[i]);
  }
}

// Limits copied from a constant table, as SQLite's `aHardLimit`.
struct db
{
  int limits[2];
  struct set vars;
};

static const int hard_limits[2] = {100, 250000};

void db_open(struct db *d)
{
  memcpy(d->limits, hard_limits, sizeof(d->limits));
}

void db_add_var(struct db *d, int x)
{
  if(d->vars.n >= (unsigned long)d->limits[1])
    return;
  if(!set_find(&d->vars, x))
    d->vars.items[d->vars.n++] = x;
}

void db_parse(struct db *d, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    db_add_var(d, x[i]);
}

// A cookie jar: at most 50 cookies per response (a per-response counter
// that only header lines increase), any number from a file.
#define FROM_HEADER 1

struct transfer
{
  unsigned char setcookies;
};

struct jar
{
  struct set cookies;
};

void jar_add(struct transfer *t, struct jar *j, int c, int flags)
{
  if(t->setcookies >= 50)
    return;
  if(!set_find(&j->cookies, c))
    j->cookies.items[j->cookies.n++] = c;
  if(flags & FROM_HEADER)
    t->setcookies++;
}

void parse_headers(
  struct transfer *t,
  struct jar *j,
  const int *c,
  int n,
  int secure)
{
  for(int i = 0; i < n; ++i)
    jar_add(t, j, c[i], FROM_HEADER | secure);
}

void load_file(
  struct transfer *t,
  struct jar *j,
  const int *c,
  int n,
  int header)
{
  for(int i = 0; i < n; ++i)
    jar_add(t, j, c[i], header ? FROM_HEADER : 0);
}

// A counter that nothing increases is not a cap.
struct other
{
  unsigned long x;
};

void add_unrelated(struct other *o, struct set *s, int v)
{
  if(o->x >= 50)
    return;
  if(!set_find(s, v))
    s->items[s->n++] = v;
}

void fill_unrelated(struct other *o, struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
    add_unrelated(o, s, v[i]);
}

// Within one function: at most 50 items are collected.
int collect_delegates(const int *items, int n, int *found)
{
  int nb = 0;
  for(int i = 0; i < n; ++i)
  {
    int j;
    for(j = 0; j < nb; ++j)
      if(found[j] == items[i])
        break;
    if(j < nb)
      continue;
    if(nb < 50)
      found[nb++] = items[i];
  }
  return nb;
}

// A limit written as a constant expression (`ArraySize(aiCur)`, as in
// SQLite's whereScanNext): small.
struct scan
{
  int cur[11];
  int n;
};

void scan_add(struct scan *s, int c)
{
  if(s->n >= (int)(sizeof(s->cur) / sizeof(s->cur[0])))
    return;
  for(int j = 0; j < s->n; ++j)
    if(s->cur[j] == c)
      return;
  s->cur[s->n++] = c;
}

void scan_all(struct scan *s, const int *c, int n)
{
  for(int i = 0; i < n; ++i)
    scan_add(s, c[i]);
}

// A capacity that doubles elsewhere is not a configuration value, although
// the model stores a constant in it.
struct list
{
  int *a;
  unsigned long n;
  unsigned long alloc;
};

void list_init(struct list *l)
{
  l->alloc = 4;
}

void list_grow(struct list *l)
{
  l->alloc = l->alloc * 2;
}

void list_add(struct list *l, int x)
{
  if(l->n >= l->alloc)
    return;
  for(unsigned long i = 0; i < l->n; ++i)
    if(l->a[i] == x)
      return;
  l->a[l->n++] = x;
}

void list_fill(struct list *l, const int *x, int n)
{
  for(int i = 0; i < n; ++i)
    list_add(l, x[i]);
}
