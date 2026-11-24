// A library: its summaries are in lib.summaries, written by
//   goto-analyzer lib.c --perf-findings --perf-summaries-out lib.summaries
// (regenerate it after changing this file).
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

// Walks the list; writes another member.
struct entry *table_find(struct table *t, const char *name)
{
  t->lookups++;
  for(struct entry *e = t->head; e; e = e->next)
    if(strcmp(e->name, name) == 0)
      return e;
  return 0;
}

// Appends at the end of the list.
void table_add(struct table *t, struct entry *e)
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
