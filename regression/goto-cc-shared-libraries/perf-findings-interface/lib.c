#include <string.h>

struct entry
{
  struct entry *next;
  const char *name;
};

struct table
{
  struct entry *head;
  int lookups;
};

// Not reachable from the exported functions and objects.
struct counter
{
  int *slot;
  int n;
};

// Walks the list; writes another member.
struct entry *table_find(struct table *t, const char *name)
{
  t->lookups++;
  for(struct entry *e = t->head; e; e = e->next)
    if(strcmp(e->name, name) == 0)
      return e;
  return 0;
}

// Appends at the end of the list. The body has an internal name; the
// library exports it as table_add (as fontconfig's fcalias.h does).
__attribute__((visibility("hidden"))) void
IA__table_add(struct table *t, struct entry *e)
{
  e->next = 0;
  if(!t->head)
  {
    t->head = e;
    return;
  }
  struct entry *last = t->head;
  while(last->next)
    last = last->next;
  last->next = e;
}
extern void table_add(struct table *t, struct entry *e)
  __attribute__((alias("IA__table_add")));

// Hidden: not part of the interface.
__attribute__((visibility("hidden"))) int *counter_slot(struct counter *c)
{
  return &c->n;
}

// An exported object: its type is part of the interface.
struct table default_table;
