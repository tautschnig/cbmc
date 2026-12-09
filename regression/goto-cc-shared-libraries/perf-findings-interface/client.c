#include <stdio.h>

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

// In lib.c; their summaries come from lib.summaries.
struct entry *table_find(struct table *t, const char *name);
void table_add(struct table *t, struct entry *e);

void load(struct table *t, struct entry *entries, int n)
{
  for(int i = 0; i < n; i++)
    table_add(t, &entries[i]);
}

int count(struct table *t, const char **names, int n)
{
  int found = 0;
  for(int i = 0; i < n; i++)
    if(table_find(t, names[i]))
      found++;
  return found;
}
