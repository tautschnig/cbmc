// Sorted insertion (round 4): the walk stops at the insertion point and the
// node is linked after the trailing pointer, so the list grows by one per
// call and, when all keys are equal, each call walks the whole list.

#include <stdlib.h>

struct poll_rec
{
  int priority;
  int fd;
  struct poll_rec *next;
};

struct context
{
  struct poll_rec *poll_records;
  int n_poll_records;
};

// glib's g_main_context_add_poll_unlocked (before b9cf1c3).
static void add_poll(struct context *c, int priority, int fd)
{
  struct poll_rec *lastrec, *pollrec;
  struct poll_rec *newrec = malloc(sizeof(struct poll_rec));
  if(newrec == NULL)
    abort();
  newrec->fd = fd;
  newrec->priority = priority;
  lastrec = NULL;
  pollrec = c->poll_records;
  while(pollrec && priority >= pollrec->priority)
  {
    lastrec = pollrec;
    pollrec = pollrec->next;
  }
  if(lastrec)
    lastrec->next = newrec;
  else
    c->poll_records = newrec;
  newrec->next = pollrec;
  c->n_poll_records++;
}

// glib's g_source_attach: one insertion per file descriptor of a source.
void attach(struct context *c, const int *fds, int n, int priority)
{
  for(int i = 0; i < n; ++i)
    add_poll(c, priority, fds[i]);
}

// Negative: a search for the predecessor that does not insert.
static struct poll_rec *predecessor(struct context *c, int priority)
{
  struct poll_rec *lastrec = NULL;
  struct poll_rec *pollrec = c->poll_records;
  while(pollrec && priority >= pollrec->priority)
  {
    lastrec = pollrec;
    pollrec = pollrec->next;
  }
  return lastrec;
}

int count_predecessors(struct context *c, const int *priorities, int n)
{
  int found = 0;
  for(int i = 0; i < n; ++i)
    found += predecessor(c, priorities[i]) != NULL;
  return found;
}
