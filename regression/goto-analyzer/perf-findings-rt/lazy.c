#include <stdlib.h>

// Lazy initialisations that the first RT pilot did not see: through a
// local copy of the member (httpd's ssl_io_filter_coalesce: `ctx =
// f->ctx; ... if(!ctx) f->ctx = ctx = apr_palloc(...)`), and per element
// of an array member, tested on the same element or on the element with
// the same index of a sibling array (samba's tevent_common_add_signal:
// sig_info[signum] and oldact[signum] under sig_handlers[signum]).

typedef struct apr_pool_t apr_pool_t;
void *apr_palloc(apr_pool_t *p, unsigned long size);
void *_talloc_zero(const void *ctx, unsigned long size, const char *name);
int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
void ap_register_output_filter(const char *name, void *f, void *, int);

typedef struct conn_rec
{
  apr_pool_t *pool;
} conn_rec;
typedef struct ap_filter_t
{
  void *ctx;
  conn_rec *c;
} ap_filter_t;

struct coalesce_ctx
{
  unsigned long bytes;
  char buffer[8192];
};

// httpd's mod_ssl coalescing filter, once per connection's filter
static int ssl_io_filter_coalesce(ap_filter_t *f, int count)
{
  struct coalesce_ctx *ctx = f->ctx;
  if(count > 1 || (ctx && ctx->bytes > 0))
  {
    // negative: a lazy initialisation through the local copy
    if(!ctx)
    {
      f->ctx = ctx = apr_palloc(f->c->pool, sizeof *ctx);
      ctx->bytes = 0;
    }
  }
  return 0;
}

// samba's tevent signal state: one entry per signal number
struct sigaction_s
{
  void (*handler)(int);
};
struct handler_list
{
  struct handler_list *next;
};
struct tevent_sig_state
{
  struct handler_list *sig_handlers[65];
  struct sigaction_s *oldact[65];
  long *sig_info[65];
};
struct tevent_sig_state *sig_state;
long *events_log[65]; // a global array filled per request

static int add_signal(int signum)
{
  if(sig_state->sig_handlers[signum] == NULL)
  {
    // negative: once per signal number, under a test of the same element
    if(sig_state->sig_info[signum] == NULL)
    {
      sig_state->sig_info[signum] =
        _talloc_zero(sig_state, 64 * sizeof(long), "siginfo");
    }
    // negative: once per signal number, under a test of a sibling array
    sig_state->oldact[signum] =
      _talloc_zero(sig_state, sizeof(struct sigaction_s), "sigaction");
  }
  // RT-pool: a test of another index does not make it lazy
  if(sig_state->sig_info[0] == NULL)
    events_log[signum] = _talloc_zero(sig_state, sizeof(long), "event");
  return 0;
}

static void on_request(int fd)
{
  add_signal(fd & 63);
}

int main(void)
{
  sig_state = calloc(1, sizeof(struct tevent_sig_state));
  ap_register_output_filter(
    "SSL/TLS Coalescing Filter", ssl_io_filter_coalesce, 0, 0);
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
