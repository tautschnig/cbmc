#include <stdlib.h>

// Removals in cleanup functions: registered per request on the request's
// pool (they run when the request ends), or once at start-up.

typedef struct apr_pool_t apr_pool_t;
void apr_pool_cleanup_register(
  apr_pool_t *p,
  const void *data,
  int (*plain)(void *),
  int (*child)(void *));
void ap_hook_handler(int (*f)(struct request_rec *), void *, void *, int);
void ap_hook_child_init(void (*f)(apr_pool_t *), void *, void *, int);

typedef struct request_rec
{
  apr_pool_t *pool;
  int id;
} request_rec;

struct entry
{
  struct entry *next;
  int id;
};

struct entry *active;   // negative: the cleanup per request removes it
struct entry *recorded; // RT-ins: the cleanup only runs at shutdown
struct entry *bounded;  // negative: every caller checks a count
int bounded_count;
apr_pool_t *pchild;

static int unlink_active(void *data)
{
  struct entry *e = data;
  struct entry **p = &active;
  while(*p != NULL && *p != e)
    p = &(*p)->next;
  if(*p != NULL)
    *p = e->next;
  free(e);
  return 0;
}

static int free_recorded(void *data)
{
  while(recorded != NULL)
  {
    struct entry *e = recorded;
    recorded = e->next;
    free(e);
  }
  return 0;
}

static void add_bounded(int id)
{
  struct entry *e = malloc(sizeof(struct entry));
  e->id = id;
  e->next = bounded;
  bounded = e;
  bounded_count++;
}

static void child_init(apr_pool_t *p)
{
  apr_pool_cleanup_register(pchild, NULL, free_recorded, NULL);
}

static int handler(request_rec *r)
{
  struct entry *a = malloc(sizeof(struct entry));
  a->id = r->id;
  a->next = active;
  active = a;
  apr_pool_cleanup_register(r->pool, a, unlink_active, NULL);
  struct entry *b = malloc(sizeof(struct entry));
  b->id = r->id;
  b->next = recorded;
  recorded = b;
  if(bounded_count < 64)
    add_bounded(r->id);
  return 0;
}

static int other_handler(request_rec *r)
{
  if(bounded_count < 32)
    add_bounded(-r->id);
  return 0;
}

void register_hooks(void)
{
  ap_hook_handler(handler, 0, 0, 0);
  ap_hook_handler(other_handler, 0, 0, 0);
  ap_hook_child_init(child_init, 0, 0, 0);
}
