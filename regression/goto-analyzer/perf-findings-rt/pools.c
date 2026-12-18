#include <stdlib.h>

// httpd-like pools and per-connection allocators (APR).

typedef struct apr_pool_t apr_pool_t;
typedef struct apr_allocator_t apr_allocator_t;
void *apr_palloc(apr_pool_t *p, unsigned long size);
int apr_pool_create(apr_pool_t **p, apr_pool_t *parent);
int apr_pool_create_ex(
  apr_pool_t **p,
  apr_pool_t *parent,
  void *abort_fn,
  apr_allocator_t *allocator);
void apr_pool_destroy(apr_pool_t *p);
int apr_allocator_create(apr_allocator_t **a);
void apr_allocator_max_free_set(apr_allocator_t *a, unsigned long size);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
void ap_hook_handler(int (*f)(struct request_rec *), void *, void *, int);
void ap_hook_pre_connection(int (*f)(struct conn_rec *), void *, void *, int);
void ap_hook_pre_config(int (*f)(apr_pool_t *), void *, void *, int);

typedef struct process_rec
{
  apr_pool_t *pool;
} process_rec;
typedef struct server_rec
{
  process_rec *process;
} server_rec;
typedef struct conn_rec
{
  apr_pool_t *pool;
} conn_rec;
typedef struct request_rec
{
  apr_pool_t *pool;
  conn_rec *connection;
  server_rec *server;
} request_rec;
typedef struct cmd_parms
{
  apr_pool_t *pool;
} cmd_parms;

typedef struct command_rec
{
  const char *name;
  const char *(*func)(cmd_parms *, void *, const char *);
} command_rec;

struct conn_state
{
  char *buf;
  unsigned long cap;
  char *tmp;
};
struct conn_state *states[64];

unsigned long max_mem_free;

int request_handler(request_rec *r)
{
  // RT-pool: per request from the connection's pool
  char *a = apr_palloc(r->connection->pool, 64);
  // RT-pool: per request from the process pool
  char *b = apr_palloc(r->server->process->pool, 32);
  // negative: from the request's pool
  char *c = apr_palloc(r->pool, 128);
  // negative: a subpool destroyed after the work
  apr_pool_t *sub;
  apr_pool_create(&sub, r->connection->pool);
  char *d = apr_palloc(sub, 256);
  apr_pool_destroy(sub);
  a[0] = b[0] = c[0] = d[0] = 0;
  // RT-cap: a per-connection buffer grown to the request and never shrunk
  struct conn_state *cs = states[a[1]];
  unsigned long need = (unsigned long)(unsigned char)a[2] * 1024;
  if(need > cs->cap)
  {
    cs->buf = realloc(cs->buf, need);
    cs->cap = need;
  }
  // negative: grown per request and freed at its end
  cs->tmp = realloc(cs->tmp, need);
  free(cs->tmp);
  cs->tmp = NULL;
  return 0;
}

int pre_connection(conn_rec *c)
{
  // negative: once per connection
  char *p = apr_palloc(c->pool, 100);
  p[0] = 0;
  return 0;
}

const char *set_option(cmd_parms *cmd, void *config, const char *value)
{
  // negative: configuration
  char *p = apr_palloc(cmd->pool, 100);
  p[0] = value[0];
  return 0;
}

const command_rec commands[] = {{"Option", set_option}, {0, 0}};

int pre_config(apr_pool_t *pconf)
{
  max_mem_free = 2048 * 1024;
  return 0;
}

void listener(void)
{
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
    // RT-pool: an allocator per accepted connection that keeps 2 MiB
    apr_allocator_t *allocator = NULL;
    apr_pool_t *ptrans;
    apr_allocator_create(&allocator);
    apr_allocator_max_free_set(allocator, max_mem_free);
    apr_pool_create_ex(&ptrans, NULL, NULL, allocator);
    // negative: a small free limit
    apr_allocator_t *small = NULL;
    apr_pool_t *pscratch;
    apr_allocator_create(&small);
    apr_allocator_max_free_set(small, 32768);
    apr_pool_create_ex(&pscratch, NULL, NULL, small);
  }
}

int main(void)
{
  ap_hook_handler(request_handler, 0, 0, 0);
  ap_hook_pre_connection(pre_connection, 0, 0, 0);
  ap_hook_pre_config(pre_config, 0, 0, 0);
  // negative: one allocator for the process
  apr_allocator_t *global = NULL;
  apr_allocator_create(&global);
  listener();
  return 0;
}
