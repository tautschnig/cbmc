#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char xmlChar;
xmlChar *xmlStrncat(xmlChar *cur, const xmlChar *add, int len);

// A callee that appends to a string held in a member of its argument.
struct node
{
  xmlChar *content;
  int type;
};

void add_content(struct node *cur, const xmlChar *s, int len)
{
  cur->content = xmlStrncat(cur->content, s, len);
}

// Positive: the loop appends one character at a time.
void load_text(struct node *n, const xmlChar *text, int len)
{
  for(int i = 0; i < len; i++)
    add_content(n, &text[i], 1);
}

// Negative: the loop starts a new string in each iteration.
void reset_text(struct node *n, const xmlChar *text, int len)
{
  for(int i = 0; i < len; i++)
  {
    n->content = 0;
    add_content(n, &text[i], 1);
  }
}

// A callee that appends to a list reached through two members, by walking
// to its end.
struct attr
{
  struct attr *next;
  const char *name;
};
struct elem
{
  struct attr *properties;
};
struct ctxt
{
  struct elem *node;
  int depth;
};

void add_attr(struct ctxt *c, struct attr *a)
{
  if(c->node->properties == 0)
    c->node->properties = a;
  else
  {
    struct attr *prev = c->node->properties;
    while(prev->next != 0)
      prev = prev->next;
    prev->next = a;
  }
}

// Positive: all attributes are appended to the same list.
void start_element(struct ctxt *c, struct attr **attrs, int n)
{
  for(int i = 0; i < n; i++)
    add_attr(c, attrs[i]);
}

// Negative: each attribute goes to a different element.
void spread(struct ctxt *c, struct elem **elems, struct attr **attrs, int n)
{
  for(int i = 0; i < n; i++)
  {
    c->node = elems[i];
    add_attr(c, attrs[i]);
  }
}

// A callee that grows a block held in a member by one element per call.
struct factors
{
  long *p;
  long n;
};

void factor_insert(struct factors *f, long x)
{
  long n = f->n;
  long *p = f->p;
  p = realloc(p, (n + 1) * sizeof p[0]);
  p[n] = x;
  f->p = p;
  f->n = n + 1;
}

// Positive: one reallocation per factor found.
void factor_fill(struct factors *f, long m)
{
  for(long i = 2; i < m; i++)
    if(m % i == 0)
      factor_insert(f, i);
}

// A callee with geometric growth.
void factor_insert_doubling(struct factors *f, long x)
{
  long n = f->n;
  long *p = f->p;
  if((n & (n - 1)) == 0)
    p = realloc(p, 2 * (n + 1) * sizeof p[0]);
  p[n] = x;
  f->p = p;
  f->n = n + 1;
}

// Negative: the callee grows the block geometrically.
void factor_fill_doubling(struct factors *f, long m)
{
  for(long i = 2; i < m; i++)
    if(m % i == 0)
      factor_insert_doubling(f, i);
}

// A callee that inserts into a sorted array, moving the tail.
struct item
{
  const char *s;
};
struct list
{
  struct item *items;
  unsigned long nr, alloc;
};
unsigned long list_find(struct list *l, const char *s);

void list_insert(struct list *l, const char *s)
{
  unsigned long i = list_find(l, s);
  if(l->nr + 1 > l->alloc)
  {
    l->alloc = (l->alloc + 16) * 3 / 2;
    l->items = realloc(l->items, l->alloc * sizeof *l->items);
  }
  memmove(l->items + i + 1, l->items + i, (l->nr - i) * sizeof *l->items);
  l->items[i].s = s;
  l->nr++;
}

// Positive (assumed: list_find has no body): n insertions cost O(n^2).
void list_build(struct list *l, const char **v, int n)
{
  for(int i = 0; i < n; i++)
    list_insert(l, v[i]);
}

// Negative: the list is emptied in each iteration.
void list_rebuild(struct list *l, const char **v, int n)
{
  for(int i = 0; i < n; i++)
  {
    l->nr = 0;
    list_insert(l, v[i]);
  }
}

// A callee that walks a list held in a member of its argument (and writes
// another member).
struct elt
{
  struct elt *next;
  const char *name;
};
struct lst
{
  struct elt *head;
};
struct handle
{
  struct lst headers;
  int out;
};

int count_headers(struct handle *h, const char *name)
{
  int n = 0;
  for(struct elt *e = h->headers.head; e; e = e->next)
    if(strcmp(e->name, name) == 0)
      n++;
  h->out = n;
  return n;
}

// Positive: each lookup walks the same list.
void client(struct handle *h, const char **names, int k)
{
  for(int i = 0; i < k; i++)
    printf("%d\n", count_headers(h, names[i]));
}

// Negative: the loop changes the list.
void client_pop(struct handle *h, const char **names, int k)
{
  for(int i = 0; i < k; i++)
  {
    printf("%d\n", count_headers(h, names[i]));
    if(h->headers.head)
      h->headers.head = h->headers.head->next;
  }
}

// A callee that walks the chain of ancestors.
struct tnode
{
  struct tnode *parent;
  const char *lang;
  int ns;
};

int find_ns(const struct tnode *n)
{
  for(; n; n = n->parent)
    if(n->ns)
      return 1;
  return 0;
}

// Positive: the loop climbs the chain, and each iteration walks the rest.
const char *get_lang(const struct tnode *cur)
{
  while(cur)
  {
    if(find_ns(cur) && cur->lang)
      return cur->lang;
    cur = cur->parent;
  }
  return 0;
}
