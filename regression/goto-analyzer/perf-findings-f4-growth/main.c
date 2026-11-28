#include <stdlib.h>
#include <string.h>

// A sorted array: inserting moves the tail, so its cost is linear in nr.
struct list
{
  const char **items;
  unsigned long nr, alloc;
};
unsigned long list_find(struct list *l, const char *s);

void list_insert(struct list *l, const char *s)
{
  unsigned long i = list_find(l, s);
  if(l->nr + 1 > l->alloc)
  {
    l->alloc = (l->alloc + 16) * 3 / 2;
    l->items = realloc(l->items, l->alloc * sizeof *l->items);
  }
  memmove(l->items + i + 1, l->items + i, (l->nr - i) * sizeof *l->items);
  l->items[i] = s;
  l->nr++;
}

// Positive: n sorted insertions cost O(n^2).
void list_build(struct list *l, const char **v, int n)
{
  for(int i = 0; i < n; i++)
    list_insert(l, v[i]);
}

// Negative: the insertion is on a one-time path of the loop (guarded by a
// flag that it sets), so the growth does not repeat.
void list_insert_once(struct list *l, const char **v, int n)
{
  int inserted = 0;
  for(int i = 0; i < n; i++)
  {
    if(!inserted && v[i][0] == '*')
    {
      list_insert(l, v[i]);
      inserted = 1;
    }
  }
}

// The list grows only while it is prepared (once, guarded by a flag), and
// lookups that prepare it first cost O(nr) through that path only.
struct table
{
  struct list entries;
  int prepared;
};
const char *next_entry(void);

static void prepare(struct table *t)
{
  if(t->prepared)
    return;
  const char *e;
  while((e = next_entry()) != NULL)
    list_insert(&t->entries, e);
  t->prepared = 1;
}

unsigned long table_lookup(struct table *t, const char *key)
{
  prepare(t);
  return list_find(&t->entries, key);
}

// Negative: the growth in table_lookup is on a one-time path.
void lookup_all(struct table *t, const char **keys, int n)
{
  for(int i = 0; i < n; i++)
    table_lookup(t, keys[i]);
}

// A read buffer whose index is reset when the buffer is compacted.
struct session
{
  char buffer[32768];
  unsigned long readidx, half;
};

void transport_read(struct session *s)
{
  if(s->readidx > s->half)
  {
    memmove(s->buffer, s->buffer + s->readidx, s->readidx);
    s->readidx = 0;
  }
  s->readidx += 16;
}

// Negative: transport_read also resets the index it increases.
void wait_packet(struct session *s, int n)
{
  for(int i = 0; i < n; i++)
    transport_read(s);
}

// An output buffer that is flushed: the pending size also decreases.
struct output
{
  char *buffer;
  unsigned long pending, sent;
};

void put_byte(struct output *o, char c)
{
  memmove(o->buffer + 1, o->buffer, o->pending);
  o->buffer[0] = c;
  o->pending++;
  if(o->sent > 0)
    o->pending -= o->sent;
}

// Negative: put_byte also decreases the size it increases.
void put_all(struct output *o, const char *s, int n)
{
  for(int i = 0; i < n; i++)
    put_byte(o, s[i]);
}

// A fixed buffer: the position is compared with its capacity.
struct fixed
{
  char buffer[800];
  unsigned long pos;
};

void fixed_insert(struct fixed *f, char c)
{
  if(f->pos + 1 >= 800)
    return;
  memmove(f->buffer + 1, f->buffer, f->pos);
  f->buffer[0] = c;
  f->pos += 1;
}

// Negative: the position is bounded by the capacity of the buffer.
void fixed_fill(struct fixed *f, const char *s, int n)
{
  for(int i = 0; i < n; i++)
    fixed_insert(f, s[i]);
}

// A callee whose cost does not grow with the position: it copies what is
// left of a fixed buffer.
void fixed_rest(struct fixed *f, const char *s)
{
  memcpy(f->buffer + f->pos, s, 799 - f->pos);
  f->pos += 1;
}

// Negative: the cost of fixed_rest decreases as pos grows.
void rest_fill(struct fixed *f, const char *s, int n)
{
  for(int i = 0; i < n; i++)
    fixed_rest(f, s);
}
