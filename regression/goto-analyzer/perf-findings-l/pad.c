#include <arpa/inet.h>
#include <netinet/in.h>

#include "public.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gen_ndr/wire.h"

void *palloc(size_t size);
int epoll_wait(int epfd, void *events, int maxevents, int timeout);

// L-pad: 56 -> 40 bytes, glibc chunks 64 -> 48, one per input line
struct record
{
  char kind;
  long id;
  char flag;
  long offset;
  char mark;
  long length;
  struct record *next;
};

// L-chunk: 96 -> 88 bytes crosses glibc's size classes (112 -> 96), one
// per connection; an address kept as text and a state kept as a string
struct session
{
  int fd;
  long started;
  int port;
  char peer[46];
  char status[16];
  struct session *next;
};

// L-chunk by narrowing: 136 bytes take 264 in PostgreSQL's AllocSet, 128
// bytes would take 136 (the four int counters as 16 bits)
struct tuple
{
  struct tuple *next;
  long values[14];
  int natts;
  int nulls;
  int width;
  int flags;
};

// the size class absorbs the reorder: 32 -> 24 bytes, both 40 in an
// AllocSet (the probe's PartitionRangeBound) and 40 -> 32 bytes, both 48
// in glibc
struct bound
{
  int kind;
  long value;
  int inclusive;
  long index;
};

struct span
{
  int start;
  long first;
  int end;
  long last;
  struct span *next;
};

// few instances: allocated once
struct settings
{
  char verbose;
  long timeout;
  char debug;
  long retries;
};

// freed where it is allocated
struct scratch
{
  char kind;
  long value;
  char flag;
  long other;
};

// aligned to a cache line on purpose
struct counter
{
  char a;
  long b[7];
  char c;
  long d[7];
  char e;
  struct counter *next;
} __attribute__((aligned(64)));

// written to a file as raw bytes: the order is the file format
struct disk_header
{
  char magic;
  long size;
  char version;
  long offset;
};

struct record *records;
struct session *sessions;
struct tuple *tuples;
struct bound *last_bound;
struct span *spans;
struct settings *settings;
struct counter *counters;
struct public_record *public_records;
struct wire_entry *wire_entries;
long total;

void read_records(FILE *f)
{
  char line[256];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct record *r = malloc(sizeof(struct record));
    r->kind = line[0];
    r->next = records;
    records = r;
    struct bound *b = palloc(sizeof(struct bound));
    b->value = line[3];
    last_bound = b;
    struct span *s = malloc(sizeof(struct span));
    s->next = spans;
    spans = s;
    struct tuple *t = palloc(sizeof(struct tuple));
    t->next = tuples;
    tuples = t;
    struct scratch *x = malloc(sizeof(struct scratch));
    x->value = line[1];
    total += x->value;
    free(x);
    struct counter *c = malloc(sizeof(struct counter));
    c->next = counters;
    counters = c;
    struct public_record *p = malloc(sizeof(struct public_record));
    p->next = public_records;
    public_records = p;
    struct wire_entry *w = malloc(sizeof(struct wire_entry));
    w->next = wire_entries;
    wire_entries = w;
    struct disk_header *h = malloc(sizeof(struct disk_header));
    h->size = line[2];
    fwrite(h, sizeof(struct disk_header), 1, stdout);
    (void)h;
  }
}

void accept_session(int fd, struct in_addr *addr)
{
  struct session *s = calloc(1, sizeof(struct session));
  s->fd = fd;
  inet_ntop(AF_INET, addr, s->peer, sizeof(s->peer));
  strcpy(s->status, "open");
  s->next = sessions;
  sessions = s;
}

void close_session(struct session *s)
{
  struct in_addr a;
  inet_pton(AF_INET, s->peer, &a);
  if(strcmp(s->status, "open") == 0)
    strcpy(s->status, "closed");
}

int main(int argc, char **argv)
{
  settings = malloc(sizeof(struct settings));
  settings->verbose = argc > 1;
  read_records(stdin);
  char events[64];
  struct in_addr addr;
  for(;;)
  {
    int n = epoll_wait(3, events, 8, -1);
    for(int i = 0; i < n; ++i)
      accept_session(i, &addr);
    if(sessions != NULL)
      close_session(sessions);
  }
  return 0;
}
