#include <stdlib.h>

// Set-up and connection-level callbacks that the first RT pilot read as
// request roots: an httpd hook that mod_ssl runs while it configures OCSP
// stapling (mod_md's md_ocsp_prime_status, registered with
// ap_hook_ssl_ocsp_prime_hook: its function gets a server_rec, no request
// or connection), mod_http2's protocol_switch hook (once per connection),
// and a template function's prepare callback (syslog-ng's
// TEMPLATE_FUNCTION, run when the configuration's templates are compiled).

typedef struct apr_pool_t apr_pool_t;
typedef struct apr_hash_t apr_hash_t;
void *apr_palloc(apr_pool_t *p, unsigned long size);
void apr_hash_set(apr_hash_t *ht, const void *key, long klen, const void *v);
void *apr_hash_get(apr_hash_t *ht, const void *key, long klen);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);

typedef struct server_rec
{
  int port;
} server_rec;
typedef struct conn_rec
{
  apr_pool_t *pool;
} conn_rec;
typedef struct request_rec
{
  apr_pool_t *pool;
  conn_rec *connection;
  const char *uri;
} request_rec;

void ap_hook_ssl_ocsp_prime_hook(
  int (*f)(server_rec *, apr_pool_t *, const char *),
  void *,
  void *,
  int);
void ap_hook_protocol_switch(
  int (*f)(conn_rec *, request_rec *, server_rec *, const char *),
  void *,
  void *,
  int);
void ap_hook_handler(int (*f)(request_rec *), void *, void *, int);
void ap_hook_note_auth_failure(
  int (*f)(request_rec *, const char *),
  void *,
  void *,
  int);

apr_hash_t *ocsp_status; // negative: filled while OCSP is configured
apr_hash_t *seen_uris;   // RT-cache: per request, never emptied

struct note
{
  struct note *next;
  const char *text;
};
struct note *failures; // RT-ins: a request hook that is not in the list
struct note *macros;   // negative: filled by a template's prepare
struct note *outputs;  // RT-ins: filled by a template's eval per message

// mod_md: called while mod_ssl configures stapling for server s
static int md_ocsp_prime_status(server_rec *s, apr_pool_t *p, const char *id)
{
  char *key = apr_palloc(p, 32);
  key[0] = id[0];
  apr_hash_set(ocsp_status, key, 32, s);
  return 0;
}

// mod_http2: once per connection that switches to h2c
static int
h2_protocol_switch(conn_rec *c, request_rec *r, server_rec *s, const char *p)
{
  // negative: one decoded settings header per connection
  char *settings = apr_palloc(c->pool, 64);
  settings[0] = p[0];
  return 0;
}

static int handler(request_rec *r)
{
  if(apr_hash_get(ocsp_status, r->uri, 32) == NULL)
    apr_hash_get(seen_uris, r->uri, -1);
  apr_hash_set(seen_uris, r->uri, -1, r);
  return 0;
}

static int note_auth_failure(request_rec *r, const char *type)
{
  struct note *n = malloc(sizeof(struct note));
  n->text = type;
  n->next = failures;
  failures = n;
  return 0;
}

// syslog-ng's template functions
struct template_function
{
  unsigned long size;
  int (*prepare)(void *state, int argc, char **argv);
  void (*eval)(void *state, const char *msg);
};

static int tf_macro_prepare(void *state, int argc, char **argv)
{
  struct note *n = malloc(sizeof(struct note));
  n->text = argv[0];
  n->next = macros;
  macros = n;
  return argc;
}

static void tf_macro_eval(void *state, const char *msg)
{
  struct note *n = malloc(sizeof(struct note));
  n->text = msg;
  n->next = outputs;
  outputs = n;
}

struct template_function *tf_macro_construct(void)
{
  static struct template_function func = {
    sizeof(struct note), tf_macro_prepare, tf_macro_eval};
  return &func;
}

int main(void)
{
  ap_hook_ssl_ocsp_prime_hook(md_ocsp_prime_status, 0, 0, 0);
  ap_hook_protocol_switch(h2_protocol_switch, 0, 0, 0);
  ap_hook_handler(handler, 0, 0, 0);
  ap_hook_note_auth_failure(note_auth_failure, 0, 0, 0);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
