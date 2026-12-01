// F7 with the growth in the loop's own code, and direct writes in the loop
// that cannot modify the size.
struct entry
{
  void *item;
  const char *name;
};

struct array
{
  unsigned nr;
  struct entry *objects;
};

static int contains(struct array *a, void *item)
{
  unsigned nr = a->nr;
  for(unsigned i = 0; i < nr; i++)
    if(a->objects[i].item == item)
      return 1;
  return 0;
}

// Positive: the callee searches the entries kept so far, and the loop keeps
// one more (as git's object_array_remove_duplicates).
void remove_duplicates(struct array *a)
{
  unsigned nr = a->nr, src;
  struct entry *objects = a->objects;
  a->nr = 0;
  for(src = 0; src < nr; src++)
  {
    if(!contains(a, objects[src].item))
    {
      objects[a->nr] = objects[src];
      a->nr++;
    }
  }
}

int restart(void);

// Negative: the loop also resets the size.
void remove_some(struct array *a)
{
  unsigned nr = a->nr, src;
  struct entry *objects = a->objects;
  a->nr = 0;
  for(src = 0; src < nr; src++)
  {
    if(!contains(a, objects[src].item))
    {
      objects[a->nr] = objects[src];
      a->nr++;
    }
    if(restart())
      a->nr = 0;
  }
}

struct headers
{
  unsigned long len;
  void **items;
};

static void add_header(struct headers *h, void *item)
{
  for(unsigned long i = 0; i < h->len; i++)
    if(h->items[i] == item)
      return;
  h->items[h->len++] = item;
}

// Positive: the loop writes through a pointer to an unsigned long, which
// cannot be `h->len` (whose address is not taken).
void parse(struct headers *h, void **lines, int n, unsigned long *consumed)
{
  for(int i = 0; i < n; i++)
  {
    add_header(h, lines[i]);
    *consumed = (unsigned long)i;
  }
}

struct counted
{
  unsigned long len;
  void **items;
};

static void add_counted(struct counted *c, void *item)
{
  for(unsigned long i = 0; i < c->len; i++)
    if(c->items[i] == item)
      return;
  c->items[c->len++] = item;
}

unsigned long *length_of(struct counted *c)
{
  return &c->len;
}

// Negative: the size's address is taken, so the write may be to it.
void parse_counted(
  struct counted *c,
  void **lines,
  int n,
  unsigned long *consumed)
{
  for(int i = 0; i < n; i++)
  {
    add_counted(c, lines[i]);
    *consumed = (unsigned long)i;
  }
}

int main(void)
{
  return 0;
}
