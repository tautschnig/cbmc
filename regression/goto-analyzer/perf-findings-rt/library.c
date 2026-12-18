#include <stdlib.h>
#include <string.h>

// A library with a cookie jar (as curl's): cookies are added per response
// header to a list of a generic list type held in the jar; the jar removes
// expired cookies and replaces a cookie with the same name, and clients may
// clear it; nothing limits the number of cookies.

long time(long *t);

struct llist_node
{
  struct llist_node *next;
  void *ptr;
};
struct llist
{
  struct llist_node *head;
  unsigned size;
};

static void llist_append(struct llist *l, void *p, struct llist_node *n)
{
  n->ptr = p;
  n->next = l->head;
  l->head = n;
  l->size++;
}

static struct llist_node *llist_head(struct llist *l)
{
  return l->head;
}

static struct llist_node *node_next(struct llist_node *n)
{
  return n->next;
}

static void node_remove(struct llist *l, struct llist_node *n)
{
  if(l->head == n)
    l->head = n->next;
  l->size--;
}

struct cookie
{
  struct llist_node node;
  char *name;
  long expires;
};

struct jar
{
  struct llist cookies[8];
  unsigned count;
};

struct handle
{
  struct jar *jar;
  int (*on_header)(struct handle *, const char *);
};

static void remove_expired(struct jar *j)
{
  long now = time(NULL);
  for(int i = 0; i < 8; i++)
  {
    struct llist_node *n = llist_head(&j->cookies[i]);
    while(n != NULL)
    {
      struct llist_node *next = node_next(n);
      struct cookie *c = n->ptr;
      if(c->expires != 0 && c->expires < now)
      {
        node_remove(&j->cookies[i], n);
        free(c);
      }
      n = next;
    }
  }
}

static void replace_existing(struct jar *j, int h, const char *name)
{
  struct llist_node *n = llist_head(&j->cookies[h]);
  for(; n != NULL; n = node_next(n))
  {
    struct cookie *c = n->ptr;
    if(strcmp(c->name, name) == 0)
    {
      node_remove(&j->cookies[h], n);
      free(c);
      break;
    }
  }
}

static int cookie_add(struct jar *j, const char *line)
{
  remove_expired(j);
  int h = line[0] & 7;
  replace_existing(j, h, line);
  struct cookie *c = malloc(sizeof(struct cookie));
  c->name = strdup(line);
  c->expires = 0;
  llist_append(&j->cookies[h], c, &c->node);
  j->count++;
  return 0;
}

static int header_callback(struct handle *h, const char *line)
{
  if(strncmp(line, "Set-Cookie:", 11) == 0)
    return cookie_add(h->jar, line + 11);
  return 0;
}

void jar_clear(struct handle *h)
{
  for(int i = 0; i < 8; i++)
  {
    struct llist_node *n = llist_head(&h->jar->cookies[i]);
    while(n != NULL)
    {
      struct llist_node *next = node_next(n);
      node_remove(&h->jar->cookies[i], n);
      free(n->ptr);
      n = next;
    }
  }
}

struct handle *handle_new(void)
{
  struct handle *h = calloc(1, sizeof(struct handle));
  h->jar = calloc(1, sizeof(struct jar));
  h->on_header = header_callback;
  return h;
}

int handle_perform(struct handle *h, const char **headers, int n)
{
  for(int i = 0; i < n; i++)
    h->on_header(h, headers[i]);
  return 0;
}
