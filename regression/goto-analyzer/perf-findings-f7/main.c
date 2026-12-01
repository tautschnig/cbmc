#include <stdlib.h>
#include <string.h>

// A set kept as an unsorted array: adding searches all items first.
struct set
{
  const char *items[100000];
  unsigned long n;
};

void set_add(struct set *s, const char *x)
{
  for(unsigned long i = 0; i < s->n; i++)
  {
    if(strcmp(s->items[i], x) == 0)
      return;
  }
  s->items[s->n++] = x;
}

// Positive: one call per item, each linear in the items so far.
void set_build(struct set *s, const char **v, int n)
{
  for(int i = 0; i < n; i++)
    set_add(s, v[i]);
}

// Named variables: the lookup and the addition are separate functions,
// called by a function that the loop calls.
struct vlist
{
  int *entries;
  int used;
};

int vlist_find(struct vlist *l, int key)
{
  for(int i = 0; i < l->used; i++)
  {
    if(l->entries[i] == key)
      return i;
  }
  return -1;
}

void vlist_add(struct vlist *l, int key)
{
  l->entries[l->used] = key;
  l->used = l->used + 1;
}

struct parser
{
  struct vlist vars;
  int nvar;
};

void assign_var(struct parser *p, int key)
{
  if(vlist_find(&p->vars, key) < 0)
    vlist_add(&p->vars, key);
}

// Positive: the walk and the growth are two calls below the loop.
void parse_all(struct parser *p, const int *keys, int n)
{
  for(int i = 0; i < n; i++)
    assign_var(p, keys[i]);
}

// A cookie jar: a list walked through an accessor, with insertion at the
// head.
struct cookie
{
  struct cookie *next;
  const char *name;
};

struct jar
{
  struct cookie *head;
};

struct cookie *cookie_next(struct cookie *c)
{
  return c->next;
}

void jar_add(struct jar *j, struct cookie *c)
{
  for(struct cookie *e = j->head; e; e = cookie_next(e))
  {
    if(strcmp(e->name, c->name) == 0)
      return;
  }
  c->next = j->head;
  j->head = c;
}

// Positive: the jar grows with every cookie.
void jar_load(struct jar *j, struct cookie **cookies, int n)
{
  for(int i = 0; i < n; i++)
    jar_add(j, cookies[i]);
}

// Headers kept per name in a list, appended to by walking the holders;
// the handler is called through a function pointer.
struct header
{
  struct header *next;
  int value;
};

struct request
{
  struct header *cookies;
  int count;
};

typedef void (*handlert)(struct request *, struct header *);

void header_line(struct request *r, struct header *h)
{
  struct header **ph = &r->cookies;
  while(*ph)
    ph = &(*ph)->next;
  *ph = h;
  h->next = NULL;
}

void header_count(struct request *r, struct header *h)
{
  (void)h;
  r->count = 1;
}

handlert handlers[2] = {header_line, header_count};

// Positive (assumed): one handler call per header.
void process_headers(struct request *r, struct header **h, int *kind, int n)
{
  for(int i = 0; i < n; i++)
    handlers[kind[i]](r, h[i]);
}

// Positive: within one function, the inner loop searches the items that
// the outer loop collected.
int collect_unique(const int *items, int n, int *found)
{
  int nfound = 0;
  for(int i = 0; i < n; i++)
  {
    int j;
    for(j = 0; j < nfound; j++)
    {
      if(found[j] == items[i])
        break;
    }
    if(j == nfound)
    {
      found[nfound] = items[i];
      nfound = nfound + 1;
    }
  }
  return nfound;
}

// Negative: a triangular loop over the loop's own index.
int count_pairs(const int *items, int n)
{
  int pairs = 0;
  for(int i = 0; i < n; i++)
  {
    for(int j = 0; j < i; j++)
    {
      if(items[j] == items[i])
        pairs++;
    }
  }
  return pairs;
}

// A hash table with a fixed number of buckets (O(n^2 / 63)).
struct fixed_table
{
  struct cookie *buckets[63];
};

void fixed_add(struct fixed_table *t, struct cookie *c, unsigned h)
{
  for(struct cookie *e = t->buckets[h % 63]; e; e = e->next)
  {
    if(strcmp(e->name, c->name) == 0)
      return;
  }
  c->next = t->buckets[h % 63];
  t->buckets[h % 63] = c;
}

// Positive: fixed buckets.
void fixed_load(struct fixed_table *t, struct cookie **c, unsigned *h, int n)
{
  for(int i = 0; i < n; i++)
    fixed_add(t, c[i], h[i]);
}

// A hash table that resizes: amortised constant per insertion.
struct table
{
  struct cookie **buckets;
  unsigned size;
  unsigned count;
};

void table_resize(struct table *t);

void table_add(struct table *t, struct cookie *c, unsigned h)
{
  for(struct cookie *e = t->buckets[h % t->size]; e; e = e->next)
  {
    if(strcmp(e->name, c->name) == 0)
      return;
  }
  c->next = t->buckets[h % t->size];
  t->buckets[h % t->size] = c;
  t->count++;
  if(t->count > 2 * t->size)
    table_resize(t);
}

// Negative: resizing hash table.
void table_load(struct table *t, struct cookie **c, unsigned *h, int n)
{
  for(int i = 0; i < n; i++)
    table_add(t, c[i], h[i]);
}

// A vector that grows geometrically: the copy is amortised.
struct vec
{
  int *items;
  unsigned long n, cap;
};

void vec_push(struct vec *v, int x)
{
  if(v->n == v->cap)
  {
    unsigned long newcap = v->cap * 2 + 16;
    int *items = malloc(newcap * sizeof(int));
    for(unsigned long i = 0; i < v->n; i++)
      items[i] = v->items[i];
    free(v->items);
    v->items = items;
    v->cap = newcap;
  }
  v->items[v->n++] = x;
}

// Negative: geometric growth.
void vec_fill(struct vec *v, const int *x, int n)
{
  for(int i = 0; i < n; i++)
    vec_push(v, x[i]);
}

// A set with a capacity: it never holds more than 64 items.
struct small_set
{
  int items[64];
  unsigned n;
};

void small_add(struct small_set *s, int x)
{
  for(unsigned i = 0; i < s->n; i++)
  {
    if(s->items[i] == x)
      return;
  }
  if(s->n >= 64)
    return;
  s->items[s->n++] = x;
}

// Negative: capped size.
void small_fill(struct small_set *s, const int *x, int n)
{
  for(int i = 0; i < n; i++)
    small_add(s, x[i]);
}

// A binary search tree: an insertion descends one path (its depth).
struct tnode
{
  struct tnode *left, *right;
  int key;
};

struct tree
{
  struct tnode *root;
};

void tree_add(struct tree *t, struct tnode *n)
{
  struct tnode **link = &t->root;
  struct tnode *p = t->root;
  while(p)
  {
    if(n->key < p->key)
    {
      link = &p->left;
      p = p->left;
    }
    else
    {
      link = &p->right;
      p = p->right;
    }
  }
  n->left = NULL;
  n->right = NULL;
  *link = n;
}

// Negative: a tree descent is not a list walk.
void tree_fill(struct tree *t, struct tnode **n, int c)
{
  for(int i = 0; i < c; i++)
    tree_add(t, n[i]);
}

// A builder that moves to a new state in every call: the collection walked
// and grown differs between calls.
struct state
{
  int trans[1000];
  int ntrans;
};

struct builder
{
  struct state *current;
  struct state states[1000];
  int nstates;
};

void builder_step(struct builder *b, int t)
{
  for(int i = 0; i < b->current->ntrans; i++)
  {
    if(b->current->trans[i] == t)
      return;
  }
  b->current->trans[b->current->ntrans++] = t;
  b->current = &b->states[b->nstates++ % 1000];
}

// Negative: `b->current` changes in every call.
void builder_run(struct builder *b, const int *t, int n)
{
  for(int i = 0; i < n; i++)
    builder_step(b, t[i]);
}

// A node set created lazily in the loop.
struct nodeset
{
  void *nodes[100000];
  int nr;
};
struct nodeset *nodeset_create(void);

void nodeset_add(struct nodeset *s, void *n)
{
  for(int i = 0; i < s->nr; i++)
  {
    if(s->nodes[i] == n)
      return;
  }
  s->nodes[s->nr++] = n;
}

// Positive: `seq` is assigned in the loop only while it is NULL.
struct nodeset *collect(void **nodes, int n)
{
  struct nodeset *seq = NULL;
  for(int i = 0; i < n; i++)
  {
    if(seq == NULL)
      seq = nodeset_create();
    nodeset_add(seq, nodes[i]);
  }
  return seq;
}

// A buffer: appending advances the length by the size of the piece.
struct buffer
{
  char data[100000];
  unsigned long len;
};

void buffer_append_line(struct buffer *b, const char *s, unsigned long n)
{
  for(unsigned long i = 0; i < b->len; i++)
  {
    if(b->data[i] == 0)
      return;
  }
  memcpy(b->data + b->len, s, n);
  b->len += n;
}

// Negative: the length grows by a variable amount, not by one item.
void buffer_fill(struct buffer *b, const char **s, unsigned long *n, int c)
{
  for(int i = 0; i < c; i++)
    buffer_append_line(b, s[i], n[i]);
}

// Includes are recorded in a table that is searched before each addition;
// a nested document is processed with a fresh table that is restored
// afterwards.
struct include_ctxt
{
  void *tab[100000];
  int nr;
};

void process_document(struct include_ctxt *c, void **nodes, int n);

void process_nested(struct include_ctxt *c, void **nodes, int n)
{
  int saved = c->nr;
  c->nr = 0;
  process_document(c, nodes, n);
  c->nr = saved;
}

void expand_node(struct include_ctxt *c, void *node, void **nested, int n)
{
  for(int i = 0; i < c->nr; i++)
  {
    if(c->tab[i] == node)
      return;
  }
  c->tab[c->nr++] = node;
  if(n > 0)
    process_nested(c, nested, n);
}

// Positive: the nested run saves and restores the size, so it does not
// reset it.
void process_document(struct include_ctxt *c, void **nodes, int n)
{
  for(int i = 0; i < n; i++)
    expand_node(c, nodes[i], nodes, n / 2);
}

// A table that is rebuilt when the load factor exceeds 2: the rebuild walks
// all items, but only as often as the table doubles.
struct ltable
{
  int *items;
  unsigned long n, size;
};

void ltable_rebuild(struct ltable *t)
{
  int *items = malloc(4 * t->n * sizeof(int));
  for(unsigned long i = 0; i < t->n; i++)
    items[i] = t->items[i];
  free(t->items);
  t->items = items;
  t->size = 4 * t->n;
}

void ltable_add(struct ltable *t, int x)
{
  if(t->n > 2 * t->size)
    ltable_rebuild(t);
  t->items[t->n++] = x;
}

// Negative: the rebuild is amortised.
void ltable_fill(struct ltable *t, const int *x, int n)
{
  for(int i = 0; i < n; i++)
    ltable_add(t, x[i]);
}

// A cache that is emptied when it is full: its list does not grow without
// bound.
struct cache
{
  struct cookie *head;
  int limit_reached;
};

void cache_clear(struct cache *c)
{
  c->head = NULL;
}

void cache_add(struct cache *c, struct cookie *n)
{
  for(struct cookie *e = c->head; e; e = e->next)
  {
    if(e == n)
      return;
  }
  if(c->limit_reached)
    cache_clear(c);
  n->next = c->head;
  c->head = n;
}

// Negative: the list may be emptied by the call that grows it.
void cache_fill(struct cache *c, struct cookie **n, int k)
{
  for(int i = 0; i < k; i++)
    cache_add(c, n[i]);
}

// Removing a token from a list by walking the holders: an unlink, not an
// append.
struct token
{
  struct token *next;
  const void *p;
};

struct rename_ctxt
{
  struct token *tokens;
};

void token_remove(struct rename_ctxt *r, const void *p)
{
  struct token **pp;
  for(pp = &r->tokens; *pp; pp = &(*pp)->next)
  {
    if((*pp)->p == p)
    {
      *pp = (*pp)->next;
      return;
    }
  }
}

// Negative: each call shortens the list.
void remove_all(struct rename_ctxt *r, const void **p, int n)
{
  for(int i = 0; i < n; i++)
    token_remove(r, p[i]);
}
