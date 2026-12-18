#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Buffers used at their full size: not reserved for the worst case.

// libwandio's read-ahead slices: a stream read of the slice's size
struct slice
{
  char buffer[65536];
  int len;
};
long wandio_read(void *io, void *buffer, long len);

// pdfio's stream buffer: the package's own stream reader at sizeof
struct stream
{
  char buffer[8192];
  char *bufptr;
};
long stream_read(struct stream *st, char *buffer, size_t bytes)
{
  return read(3, buffer, bytes);
}

// coreutils tail's line buffers: read with the sizing constant
#define LBUF 8192
struct linebuffer
{
  char buffer[LBUF];
  size_t nbytes;
  struct linebuffer *next;
};

// libs3's growbuffer: a chunk allocated only when the last one is full
struct growbuffer
{
  int size;
  char data[65536];
  struct growbuffer *next;
};

// mtd-utils' erase blocks: a write-combining buffer flushed at its size
#define WBUF 4096
struct eraseblock
{
  int wbuf_ofs;
  char wbuf[WBUF];
};

// cairo's visual lookup tables: every index written
struct visual_info
{
  unsigned char field8_to_cube[256];
  unsigned char dither8_to_cube[256];
  struct visual_info *next;
};

// a teletext page: a fixed grid of 25 x 40 cells, cleared and filled by
// rows, decoded by a function that only reads it
struct page
{
  unsigned char raw[1000];
  struct page *next;
};

// carbon-c-relay's connection: the read buffer is read through the stream
// at its size; the metric buffer is not
struct strm
{
  long (*strmread)(struct strm *, void *, size_t);
};
struct connection
{
  struct strm *strm;
  int buflen;
  char buf[32768];
  char metric[32768];
};
void router_route(char *metric);

// Montage's column records: cleared over all indices, and the names
// copied character by character from the header line
struct column
{
  char name[4096];
  int endcol;
};

// segemehl's access points: a window that is cleared whole, and copied
// in part only for plain gzip input
struct point
{
  long out;
  unsigned char window[32768];
};

// corosync's reassembly buffers: written at the fill index, allocated per
// node
struct assembly
{
  int index;
  unsigned char data[65536];
  struct assembly *next;
};

struct slice *slices;
struct stream *streams;
struct linebuffer *lines;
struct growbuffer *gb;
struct eraseblock *blocks;
struct visual_info *visuals;
struct page *pages;
struct connection *connections;
struct column *columns;
struct point *points;
struct assembly *assemblies;

void grow_append(const char *data, int n)
{
  while(n > 0)
  {
    if(gb == NULL || gb->size == sizeof(gb->data))
    {
      struct growbuffer *b = malloc(sizeof(struct growbuffer));
      b->size = 0;
      b->next = gb;
      gb = b;
    }
    int k = sizeof(gb->data) - gb->size;
    if(k > n)
      k = n;
    memcpy(&gb->data[gb->size], data, k);
    gb->size += k;
    data += k;
    n -= k;
  }
}

int decode_page(const unsigned char *grid, unsigned char *raw)
{
  int sum = 0;
  for(int i = 0; i < 1000; ++i)
    sum += raw[i] + grid[i];
  return sum;
}

void read_header(const char *dval)
{
  int ncol = 0;
  int j = 0;
  int headlen = strlen(dval);
  columns = malloc(64 * sizeof(struct column));
  for(int i = 0; i < 64; ++i)
  {
    for(int k = 0; k < 4096; ++k)
      columns[i].name[k] = '\0';
  }
  for(int i = 0; i < headlen; ++i)
  {
    if(dval[i] == '|')
    {
      columns[ncol].endcol = i;
      ++ncol;
      j = 0;
    }
    else
    {
      columns[ncol].name[j] = dval[i];
      ++j;
    }
  }
}

void per_line(void *io, int fd, const char *line, int n, int row)
{
  struct slice *s = malloc(sizeof(struct slice));
  s->len = wandio_read(io, s->buffer, sizeof(s->buffer));
  slices = s;

  struct stream *st = malloc(sizeof(struct stream));
  stream_read(st, st->buffer, sizeof(st->buffer));
  st->bufptr = st->buffer;
  streams = st;

  struct linebuffer *lb = malloc(sizeof(struct linebuffer));
  lb->nbytes = read(fd, lb->buffer, LBUF);
  lb->next = lines;
  lines = lb;

  grow_append(line, n);

  struct eraseblock *e = malloc(sizeof(struct eraseblock));
  e->wbuf_ofs = 0;
  memcpy(e->wbuf + e->wbuf_ofs, line, n);
  pwrite(fd, e->wbuf, WBUF, 0);
  blocks = e;

  struct visual_info *v = malloc(sizeof(struct visual_info));
  for(int i = 0; i < 256; ++i)
  {
    v->field8_to_cube[i] = i * 3 / 255;
    v->dither8_to_cube[i] = (i * 5) & 0xff;
  }
  v->next = visuals;
  visuals = v;

  struct page *p = malloc(sizeof(struct page));
  memset(p->raw, 0, sizeof(p->raw));
  for(int i = 0; i < 40; ++i)
    p->raw[i + row * 40] = line[i];
  decode_page(p->raw, p->raw);
  p->next = pages;
  pages = p;

  struct connection *c = malloc(sizeof(struct connection));
  c->buflen = 0;
  c->strm->strmread(
    c->strm, c->buf + c->buflen, sizeof(c->buf) - 1 - c->buflen);
  router_route(c->metric);
  connections = c;

  struct point *pt = malloc(sizeof(struct point));
  memset(pt->window, 0, 32768);
  if(n > 0)
    memcpy(pt->window, line, n);
  points = pt;

  struct assembly *a = malloc(sizeof(struct assembly));
  a->index = 0;
  memcpy(&a->data[a->index], line, n);
  a->index += n;
  a->next = assemblies;
  assemblies = a;
}

int main(int argc, char **argv)
{
  char line[4096];
  read_header(argv[1]);
  int row = 0;
  while(fgets(line, sizeof(line), stdin) != NULL)
    per_line(stdin, 0, line, strlen(line), row++ % 25);
  return 0;
}
