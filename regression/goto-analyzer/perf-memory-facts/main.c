#include <sys/resource.h>

#include "private.h"
#include "public.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// allocators and containers without bodies in the model
void *talloc_named_const(const void *context, size_t size, const char *name);
void *palloc(size_t size);
void *apr_palloc(void *pool, size_t size);
void *ngx_palloc(void *pool, size_t size);
void *obstack_alloc(void *obstack, size_t size);
void g_hash_table_insert(void *table, void *key, void *value);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
int event_add_handler(int fd, void (*handler)(int));
void external_keep(void *p);

// a record per input line: a hole after `kind`, and an inline path buffer
struct record
{
  char kind;
  long offset;
  char path[4096];
  struct record *next;
};

// set once at start-up
struct config
{
  int port;
  char *name;
};

// per connection
struct conn
{
  int fd;
  char peer[46];
  struct conn *next;
  char *buffer;
  void (*handler)(struct conn *);
};

struct node
{
  struct node *next;
  int value;
};

// a list built by appending at its tail, as rsyslog's output channels
struct channel
{
  struct channel *next;
  int id;
};

struct channels
{
  struct channel *root;
  struct channel *last;
} channels;

// a list whose tail is kept as a pointer to the last link, as cvs's
// messages
struct msg
{
  struct msg *next;
  int code;
};
struct msg *msg_chain;
struct msg **msg_chain_end = &msg_chain;

struct record *records;
struct config *config;
struct conn *connections;
struct node *stack;
struct node *config_list;
struct node *pending;
void *sessions;
int max_clients;
struct conn *slots;
struct conn **by_fd;
int *open_fds;
int cache_count;
struct node *cache;
struct node *lru;

// an allocation wrapper
void *checked_alloc(size_t n)
{
  void *p = malloc(n);
  if(p == NULL)
    exit(1);
  return p;
}

// a constructor: the caller keeps the object
struct node *node_new(int value)
{
  struct node *n = checked_alloc(sizeof(struct node));
  n->value = value;
  n->next = NULL;
  return n;
}

// an out-parameter constructor
int node_create(struct node **out, int value)
{
  struct node *n = malloc(sizeof(struct node));
  if(n == NULL)
    return -1;
  n->value = value;
  *out = n;
  return 0;
}

// removal through a helper, seen through its summary
void list_remove(struct node **head, struct node *n)
{
  struct node **p = head;
  while(*p != NULL && *p != n)
    p = &(*p)->next;
  if(*p != NULL)
    *p = n->next;
}

void channel_construct(int id)
{
  struct channel *c = malloc(sizeof(struct channel));
  c->id = id;
  c->next = NULL;
  if(channels.root == NULL)
    channels.root = c;
  else
    channels.last->next = c;
  channels.last = c;
}

void load_config(const char *file)
{
  config = malloc(sizeof(struct config));
  config->port = 80;
  config->name = strdup(file);
  for(int i = 0; i < 3; ++i)
    channel_construct(i);
  for(int i = 0; i < 3; ++i)
  {
    struct node *n = node_new(i);
    n->next = config_list;
    config_list = n;
  }
}

void parse_options(int argc, char **argv)
{
  if(argc > 2)
    max_clients = atoi(argv[2]);
}

void read_records(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct record *r = checked_alloc(sizeof(struct record));
    r->kind = line[0];
    r->next = records;
    records = r;
  }
}

void push(int v)
{
  struct node *n = malloc(sizeof(struct node));
  n->value = v;
  n->next = stack;
  stack = n;
}

int pop(void)
{
  struct node *n = stack;
  stack = n->next;
  int v = n->value;
  free(n);
  return v;
}

void on_readable(int fd)
{
  // per request: a session in a global table, never removed
  char *key = malloc(16);
  snprintf(key, 16, "%d", fd);
  g_hash_table_insert(sessions, key, key);
  // messages queued and flushed per request
  message_add(fd);
  message_flush();
  // a scratch buffer freed again
  char *scratch = malloc(512);
  scratch[0] = 0;
  free(scratch);
  // a node pushed and popped
  push(fd);
  pop();
  // queued, removed by the helper when done
  struct node *q = node_new(fd);
  q->next = pending;
  pending = q;
  if(fd > 100)
    list_remove(&pending, q);
  // capped: a count compared with a limit before the insertion
  if(cache_count < 1000)
  {
    struct node *c;
    if(node_create(&c, fd) == 0)
    {
      c->next = cache;
      cache = c;
      cache_count++;
    }
  }
  // evicted on insertion: the oldest is unlinked in the same function
  struct node *e = node_new(fd);
  e->next = lru;
  lru = e;
  struct node *old = lru->next;
  if(old != NULL)
    lru->next = old->next;
}

void message_add(int code)
{
  struct msg *m = malloc(sizeof(struct msg));
  m->code = code;
  m->next = NULL;
  *msg_chain_end = m;
  msg_chain_end = &m->next;
}

void message_flush(void)
{
  struct msg *p = msg_chain;
  while(p != NULL)
  {
    struct msg *n = p->next;
    free(p);
    p = n;
  }
  msg_chain = NULL;
  msg_chain_end = &msg_chain;
}

void conn_close(struct conn *c)
{
  struct conn **p = &connections;
  while(*p != c)
    p = &(*p)->next;
  *p = c->next;
  free(c);
}

// a handler of a connection: the buffer lives as long as the connection
void conn_read(struct conn *c)
{
  if(c->buffer == NULL)
    c->buffer = malloc(8192);
  // passed to a function that is not known
  void *opaque = malloc(64);
  external_keep(opaque);
}

void accept_client(int listener)
{
  struct conn *c = calloc(1, sizeof(struct conn));
  c->fd = listener;
  c->handler = conn_read;
  c->next = connections;
  connections = c;
  event_add_handler(c->fd, on_readable);
}

void pools(void *pool, void *ctx, void *ob)
{
  for(int i = 0; i < 1000; ++i)
  {
    void *t = talloc_named_const(ctx, 24, "t");
    void *p24 = palloc(24);
    void *p32 = palloc(32);
    void *p33 = palloc(33);
    void *pbig = palloc(9000);
    void *a = apr_palloc(pool, 13);
    void *n = ngx_palloc(pool, 13);
    void *o = obstack_alloc(ob, 5);
    void *m1 = malloc(1);
    void *m24 = malloc(24);
    void *m25 = malloc(25);
    void *m40 = malloc(40);
    (void)t, (void)p24, (void)p32, (void)p33, (void)pbig, (void)a, (void)n,
      (void)o;
    free(m1);
    free(m24);
    free(m25);
    free(m40);
  }
}

int main(int argc, char **argv)
{
  load_config(argv[1]);
  parse_options(argc, argv);
  // P-max: arrays sized by the descriptor limit and a configured maximum
  slots = calloc(getdtablesize(), sizeof(struct conn));
  long open_max = sysconf(_SC_OPEN_MAX);
  by_fd = malloc(open_max * sizeof(struct conn *));
  struct rlimit rl;
  getrlimit(RLIMIT_NOFILE, &rl);
  open_fds = malloc(rl.rlim_cur * sizeof(int));
  struct conn *clients = malloc(max_clients * sizeof(struct conn));
  (void)clients;
  struct public_entry *pe = malloc(sizeof(struct public_entry));
  struct private_entry *pv = malloc(sizeof(struct private_entry));
  (void)pe, (void)pv;
  read_records(stdin);
  pools(NULL, NULL, NULL);
  char events[64];
  for(;;)
  {
    int n = epoll_wait(3, events, 8, -1);
    for(int i = 0; i < n; ++i)
      accept_client(i);
  }
  return 0;
}
