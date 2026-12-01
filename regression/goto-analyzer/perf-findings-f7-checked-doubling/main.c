#include <stdlib.h>
#include <string.h>

// A buffer whose capacity is doubled by a checked addition (as less's xbuf
// with ckd_add): the copy is amortised.
struct xbuf
{
  unsigned char *data;
  size_t end, size, init_size;
};

static void xbuf_add(struct xbuf *x, unsigned char b)
{
  if(x->end >= x->size)
  {
    if(__builtin_add_overflow(
         x->size, x->size ? x->size : x->init_size, &x->size))
      abort();
    unsigned char *d = calloc(x->size, 1);
    if(x->data)
    {
      memcpy(d, x->data, x->end);
      free(x->data);
    }
    x->data = d;
  }
  x->data[x->end++] = b;
}

void xbuf_fill(struct xbuf *x, const unsigned char *s, size_t n)
{
  for(size_t i = 0; i < n; ++i)
    xbuf_add(x, s[i]);
}

// Positive: the capacity grows by a constant step.
static void xbuf_add_step(struct xbuf *x, unsigned char b)
{
  if(x->end >= x->size)
  {
    if(__builtin_add_overflow(x->size, x->init_size, &x->size))
      abort();
    unsigned char *d = calloc(x->size, 1);
    if(x->data)
    {
      memcpy(d, x->data, x->end);
      free(x->data);
    }
    x->data = d;
  }
  x->data[x->end++] = b;
}

void xbuf_fill_step(struct xbuf *x, const unsigned char *s, size_t n)
{
  for(size_t i = 0; i < n; ++i)
    xbuf_add_step(x, s[i]);
}
