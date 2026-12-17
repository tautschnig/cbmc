#include <arpa/inet.h>
#include <netinet/in.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// R: an IPv4 address kept as text in a per-connection record, parsed again
struct connection
{
  char peer[INET6_ADDRSTRLEN];
  char *state;
  struct connection *next;
  int fd;
  long bytes;
  char flag;
};

// L: padding after `flag` and `fd` (24 bytes, 16 when sorted)
struct padded
{
  char flag;
  long value;
  int count;
};

static struct connection *connections;
static char *names[16];

// a formatting helper that returns its buffer
static const char *ip_text(unsigned a)
{
  static char buffer[16];
  snprintf(
    buffer,
    sizeof(buffer),
    "%u.%u.%u.%u",
    a >> 24,
    (a >> 16) & 255,
    (a >> 8) & 255,
    a & 255);
  return buffer;
}

// an allocation wrapper
static void *checked_alloc(size_t n)
{
  void *p = malloc(n);
  if(!p)
    abort();
  return p;
}

// a GLib hash table as a global cache that is never pruned
typedef struct _GHashTable GHashTable;
void g_hash_table_insert(GHashTable *table, void *key, void *value);
static GHashTable *seen;

struct record
{
  char *source;
  char *destination;
};

void add_record(unsigned from, unsigned to)
{
  struct record *r = checked_alloc(sizeof(struct record));
  r->source = strdup(ip_text(from));
  r->destination = strdup(ip_text(to));
  g_hash_table_insert(seen, r->source, r);
}

int same_route(struct record *a, struct record *b)
{
  return strcmp(a->source, b->source) == 0;
}

static void address_text(struct connection *c, const struct sockaddr_in *sa)
{
  inet_ntop(AF_INET, &sa->sin_addr, c->peer, sizeof(c->peer));
}

static int same_peer(struct connection *c, struct in_addr *a)
{
  struct in_addr b;
  inet_pton(AF_INET, c->peer, &b);
  return b.s_addr == a->s_addr;
}

void accept_one(int fd, const struct sockaddr_in *sa)
{
  struct connection *c = malloc(sizeof(struct connection));
  address_text(c, sa);
  c->state = "new";
  c->fd = fd;
  // RT: linked into a list hung off a global, never unlinked
  c->next = connections;
  connections = c;
}

void close_one(struct connection *c)
{
  c->state = "closed";
}

int is_closed(struct connection *c)
{
  return strcmp(c->state, "closed") == 0;
}

int main(int argc, char **argv)
{
  struct sockaddr_in sa;
  struct in_addr a;
  memset(&sa, 0, sizeof(sa));
  for(int i = 0; i < argc; ++i)
  {
    accept_one(i, &sa);
    // G: a small allocation per item
    struct padded *p = malloc(sizeof(struct padded));
    p->flag = 1;
    // D: a copy of a string literal per item, never written to
    names[i % 16] = strdup("unnamed");
    add_record(i, i + 1);
    // G through the wrapper
    long *counter = checked_alloc(sizeof(long));
    *counter = i;
  }
  for(struct connection *c = connections; c; c = c->next)
  {
    if(same_peer(c, &a))
      close_one(c);
  }
  return 0;
}
