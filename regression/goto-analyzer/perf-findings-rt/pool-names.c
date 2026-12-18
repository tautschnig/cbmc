#include <stdlib.h>
#include <string.h>

// talloc contexts whose class came from the names of data members and from
// type-based member assignments in the first RT pilot (samba's NDR
// marshalling): ndr->current_mem_ctx, which the pull functions set to the
// object they fill and restore afterwards (NDR_PULL_SET_MEM_CTX with a
// _mem_save_* local), here a string of a struct named for a server and an
// array of a struct named for servers; a byte buffer of a local blob that
// elsewhere points to such a string; and a context member of a local
// struct that the function creates itself, which elsewhere gets the
// server's context; a child of a global string.

typedef void TALLOC_CTX;
void *talloc_named_const(const void *context, unsigned long size, char *n);
char *talloc_strdup(const void *t, const char *p);
void *_talloc_array(const void *ctx, unsigned long el, unsigned count, char *n);
int _talloc_free(void *ptr, const char *location);
int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);

struct ndr_pull
{
  void *current_mem_ctx;
  const unsigned char *data;
  unsigned offset;
};

// an RPC structure named for a server: its members are data
struct DNS_RPC_SERVER_INFO
{
  char *pszServerName;
  unsigned dwVersion;
};

// an array of a structure named for servers
struct srv_info
{
  char *name;
};
struct srv_info_ctr
{
  struct srv_info *array;
  unsigned count;
};

struct server_state
{
  TALLOC_CTX *mem_ctx;
};

struct work
{
  TALLOC_CTX *mem_ctx; // a context of the request
  int id;
};

struct server_state *the_server;
char *banner; // a global string, not a context

// the pull of a string into the current context
static int ndr_pull_charset(struct ndr_pull *ndr, const char **var)
{
  // negative: a context set per call by the pull functions
  *var = talloc_strdup(ndr->current_mem_ctx, "");
  return 0;
}

static int ndr_pull_DNS_RPC_SERVER_INFO(
  struct ndr_pull *ndr,
  struct DNS_RPC_SERVER_INFO *r)
{
  void *_mem_save_pszServerName_0 = ndr->current_mem_ctx;
  ndr->current_mem_ctx = r->pszServerName;
  ndr_pull_charset(ndr, (const char **)&r->pszServerName);
  ndr->current_mem_ctx = _mem_save_pszServerName_0;
  return 0;
}

static int ndr_pull_srv_info_ctr(struct ndr_pull *ndr, struct srv_info_ctr *r)
{
  void *_mem_save_array_0 = ndr->current_mem_ctx;
  ndr->current_mem_ctx = r->array;
  for(unsigned i = 0; i < r->count; ++i)
    ndr_pull_charset(ndr, (const char **)&r->array[i].name);
  ndr->current_mem_ctx = _mem_save_array_0;
  return 0;
}

// a hex dump into the context of its caller
static char *hex_encode(TALLOC_CTX *mem_ctx, const unsigned char *in, int n)
{
  // negative: the callers' contexts are their own buffers
  char *out = _talloc_array(mem_ctx, 1, 2 * n + 1, "char");
  for(int i = 0; i < n; ++i)
    out[2 * i] = in[i];
  return out;
}

struct data_blob
{
  unsigned char *data;
  unsigned length;
};

static void print_oid(TALLOC_CTX *mem_ctx, const unsigned char *src)
{
  struct data_blob bin_oid;
  bin_oid.length = 8;
  bin_oid.data = _talloc_array(mem_ctx, 1, bin_oid.length, "uint8_t");
  memcpy(bin_oid.data, src, bin_oid.length);
  hex_encode(bin_oid.data, bin_oid.data, bin_oid.length);
  _talloc_free(bin_oid.data, "");
}

// elsewhere a blob points into the server's name
static void blob_of_name(struct data_blob *b, struct DNS_RPC_SERVER_INFO *i)
{
  b->data = (unsigned char *)i->pszServerName;
}

// a work item whose context the function creates itself
static void do_work(int fd)
{
  struct work w;
  w.mem_ctx = talloc_named_const(NULL, 0, "work");
  w.id = fd;
  // negative: the work item's own context
  char *note = talloc_strdup(w.mem_ctx, "note");
  note[0] = 0;
  _talloc_free(w.mem_ctx, "");
}

// elsewhere a work item gets the server's context
static void server_work(struct work *w)
{
  w->mem_ctx = the_server->mem_ctx;
}

static void on_request(int fd)
{
  struct ndr_pull ndr = {NULL, NULL, 0};
  struct DNS_RPC_SERVER_INFO info;
  ndr_pull_DNS_RPC_SERVER_INFO(&ndr, &info);
  struct srv_info_ctr ctr = {NULL, 0};
  ndr_pull_srv_info_ctr(&ndr, &ctr);
  unsigned char oid[8] = {0};
  print_oid(NULL, oid);
  struct data_blob b;
  blob_of_name(&b, &info);
  do_work(fd);
  struct work w;
  server_work(&w);
  // negative: a child of a global string
  char *b2 = talloc_strdup(banner, "copy");
  b2[0] = 0;
  // RT-pool: per request from the server's context
  char *log = talloc_strdup(the_server->mem_ctx, "request");
  log[0] = 0;
}

int main(void)
{
  the_server = calloc(1, sizeof(struct server_state));
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
