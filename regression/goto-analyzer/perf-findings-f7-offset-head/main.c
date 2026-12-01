#include <stddef.h>

// Lists of same-named request headers whose heads are members of a struct,
// selected by a run-time offset from a table of handlers (as nginx's
// ngx_http_process_header_line): each call walks the list of its header.
struct elt
{
  struct elt *next;
  const char *name;
};

struct headers
{
  struct elt *host;
  struct elt *cookie;
  struct elt *other;
  unsigned count;
};

struct request
{
  struct headers headers_in;
};

typedef int (*handler_t)(struct request *, struct elt *, size_t);

struct header
{
  const char *name;
  size_t offset;
  handler_t handler;
};

static int header_line(struct request *r, struct elt *h, size_t offset)
{
  struct elt **ph = (struct elt **)((char *)&r->headers_in + offset);
  while(*ph)
    ph = &(*ph)->next;
  *ph = h;
  h->next = NULL;
  return 0;
}

static int unique_header_line(struct request *r, struct elt *h, size_t offset)
{
  struct elt **ph = (struct elt **)((char *)&r->headers_in + offset);
  if(*ph != NULL)
    return -1;
  *ph = h;
  h->next = NULL;
  return 0;
}

static struct header headers[] = {
  {"Cookie", offsetof(struct headers, cookie), header_line},
  {"Host", offsetof(struct headers, host), unique_header_line}};

struct header *find(const char *name)
{
  return name[0] == 'C' ? &headers[0] : name[0] == 'H' ? &headers[1] : NULL;
}

extern struct elt *pending;

static struct elt *read_header(struct request *r)
{
  struct elt *h = pending;
  (void)r;
  if(h != NULL)
    pending = h->next;
  return h;
}

// Positive: the loop writes only an integer member of the struct that holds
// the heads.
void process_headers(struct request *r)
{
  for(;;)
  {
    struct elt *h = read_header(r);
    if(h == NULL)
      break;
    r->headers_in.count++;
    struct header *hh = find(h->name);
    if(hh != NULL && hh->handler(r, h, hh->offset) != 0)
      break;
  }
}

// Negative: the loop clears a pointer member, which may be the head.
void process_headers_reset(struct request *r)
{
  for(;;)
  {
    struct elt *h = read_header(r);
    if(h == NULL)
      break;
    r->headers_in.other = NULL;
    struct header *hh = find(h->name);
    if(hh != NULL && hh->handler(r, h, hh->offset) != 0)
      break;
  }
}
