// F7 with calls in the loop that write only memory they allocate (nginx's
// subrequests from a pool), or one member whose address is taken.
struct pool
{
  char *last;
  char *end;
};

// A bump allocator (nginx's ngx_palloc_small): the block it returns is no
// longer reachable from the pool, so it is fresh.
static void *pool_alloc(struct pool *p, unsigned long size)
{
  char *m = p->last;
  m = (char *)(((unsigned long)m + 7) & ~7ul);
  if((unsigned long)(p->end - m) < size)
    return 0;
  p->last = m + size;
  return m;
}

struct item
{
  struct item *next;
  int v;
};

struct request
{
  struct item *items;
  struct pool *pool;
  struct request *parent;
  int count;
};

static void add_item(struct request *r, struct item *it)
{
  struct item **ph = &r->items;
  while(*ph)
    ph = &(*ph)->next;
  *ph = it;
  it->next = 0;
}

static struct request *subrequest(struct request *r)
{
  struct request *sr = pool_alloc(r->pool, sizeof *sr);
  if(!sr)
    return 0;
  sr->items = r->items;
  sr->pool = r->pool;
  sr->parent = r;
  return sr;
}

// Positive: the subrequest's fields are written in fresh memory.
void process(struct request *r, struct item *items, int n)
{
  for(int i = 0; i < n; i++)
  {
    add_item(r, &items[i]);
    if(items[i].v < 0)
      subrequest(r);
  }
}

static void reset_parent(struct request *r)
{
  struct request *pr = r->parent;
  pr->items = 0;
}

// Negative: the call writes the list head of an existing request.
void process_reset(struct request *r, struct item *items, int n)
{
  for(int i = 0; i < n; i++)
  {
    add_item(r, &items[i]);
    if(items[i].v < 0)
      reset_parent(r);
  }
}

int *count_of(struct request *r)
{
  return &r->count;
}

static void count_two(struct request *r)
{
  r->count = r->count + 2;
}

// Positive: the callee writes one member whose address is taken elsewhere,
// not the whole request.
void process_counted(struct request *r, struct item *items, int n)
{
  for(int i = 0; i < n; i++)
  {
    add_item(r, &items[i]);
    count_two(r);
  }
}

int main(void)
{
  return 0;
}
