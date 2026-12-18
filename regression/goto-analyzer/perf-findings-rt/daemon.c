#include <stdlib.h>
#include <string.h>

// An event-driven server: on_request runs per request (registered with an
// event registrar), main waits for events in a loop.

typedef struct _GHashTable GHashTable;
GHashTable *g_hash_table_new(void *hash, void *equal);
void g_hash_table_insert(GHashTable *table, void *key, void *value);
void g_hash_table_replace(GHashTable *table, void *key, void *value);
void *g_hash_table_lookup(GHashTable *table, const void *key);
int g_hash_table_remove(GHashTable *table, const void *key);
unsigned g_hash_table_size(GHashTable *table);
char *g_strdup(const char *s);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
int event_add_handler(int fd, void (*handler)(int));
int register_config_directive(const char *name, void (*handler)(const char *));
long time(long *t);

struct node
{
  struct node *next;
  char key[24];
  long expires;
};

GHashTable *sessions; // RT-ins: a session per request, never removed
GHashTable *done_ids; // negative: removed when the request ends
GHashTable *resolved; // RT-cache: looked up, filled on a miss
GHashTable *counters; // negative: a constant key (a registry of names)
struct node *history; // RT-ins: a list without removal
struct node *stack;   // negative: push and pop
struct node *config;  // negative: filled at configuration time
struct node *capped;  // negative: a cap before the insertion
int capped_count;
struct node *lru; // negative: evicted under a count
int lru_count;
struct node *timed; // kept: only expired entries are removed

// a generic list type with its own functions (as curl's Curl_llist)
struct item
{
  struct item *next;
  void *value;
};
struct list
{
  struct item *head;
  int size;
};
struct server
{
  struct list peers; // RT-ins: filled through list_add, never emptied
  struct list jobs;  // negative: emptied through list_take
};
struct server *the_server;

void list_add(struct list *l, void *value)
{
  struct item *i = malloc(sizeof(struct item));
  i->value = value;
  i->next = l->head;
  l->head = i;
  l->size++;
}

struct item *list_first(struct list *l)
{
  return l->head;
}

void list_take(struct list *l, struct item *i)
{
  if(l->head == i)
    l->head = i->next;
  l->size--;
}

struct node *node_new(const char *key)
{
  struct node *n = malloc(sizeof(struct node));
  strncpy(n->key, key, sizeof(n->key) - 1);
  n->expires = 0;
  return n;
}

void push(struct node *n)
{
  n->next = stack;
  stack = n;
}

void pop(void)
{
  struct node *n = stack;
  if(n != NULL)
  {
    stack = n->next;
    free(n);
  }
}

void expire_timed(void)
{
  long now = time(NULL);
  struct node **p = &timed;
  while(*p != NULL)
  {
    struct node *c = *p;
    if(c->expires != 0 && c->expires < now)
    {
      *p = c->next;
      free(c);
    }
    else
      p = &c->next;
  }
}

void on_directive(const char *value)
{
  struct node *n = node_new(value);
  n->next = config;
  config = n;
}

void on_request(int fd)
{
  char buf[64];
  memset(buf, 0, sizeof(buf));
  buf[0] = (char)fd;
  // RT-ins: a session per request, keyed by request data
  g_hash_table_insert(sessions, g_strdup(buf), g_strdup(buf));
  // negative: inserted and removed per request
  g_hash_table_insert(done_ids, g_strdup(buf), NULL);
  g_hash_table_remove(done_ids, buf);
  // RT-cache: a cache keyed by request data without a bound
  if(g_hash_table_lookup(resolved, buf) == NULL)
    g_hash_table_insert(resolved, g_strdup(buf), g_strdup("answer"));
  // negative: a constant key replaces the same entry
  g_hash_table_replace(counters, "requests", buf);
  // RT-ins: a history list, never shortened
  struct node *h = node_new(buf);
  h->next = history;
  history = h;
  // negative: pushed and popped
  push(node_new(buf));
  pop();
  // negative: a cap before the insertion
  if(capped_count < 1000)
  {
    struct node *c = node_new(buf);
    c->next = capped;
    capped = c;
    capped_count++;
  }
  // negative: the oldest entry is evicted under a count
  struct node *e = node_new(buf);
  e->next = lru;
  lru = e;
  lru_count++;
  if(lru_count > 100)
  {
    struct node *old = lru->next;
    lru->next = old->next;
    free(old);
    lru_count--;
  }
  // kept with a note: expired entries are removed
  struct node *t = node_new(buf);
  t->expires = fd > 10 ? time(NULL) + 60 : 0;
  t->next = timed;
  timed = t;
  expire_timed();
  // RT-ins: a container of a generic list type held in a member
  list_add(&the_server->peers, the_server);
  // negative: the same generic type, emptied per request
  list_add(&the_server->jobs, the_server);
  struct item *first = list_first(&the_server->jobs);
  list_take(&the_server->jobs, first);
}

int main(int argc, char **argv)
{
  sessions = g_hash_table_new(NULL, NULL);
  done_ids = g_hash_table_new(NULL, NULL);
  resolved = g_hash_table_new(NULL, NULL);
  counters = g_hash_table_new(NULL, NULL);
  the_server = calloc(1, sizeof(struct server));
  register_config_directive("Listen", on_directive);
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
