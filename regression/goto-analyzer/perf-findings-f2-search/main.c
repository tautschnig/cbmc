#include <stdio.h>
#include <string.h>

// F2: a loop that compares an item that changes in every iteration with
// the traversed object, and stops on the result, searches its own items;
// the size gating does not call it a large-saving candidate (breadth
// triage A: cron's in_file). A library (no main): the parameters of the
// exported functions are input.

// Unknown: each line read is compared with the user name, and the loop
// stops at the first match.
int in_file(FILE *f, const char *user)
{
  char line[256];
  while(fgets(line, sizeof(line), f))
  {
    if(strcmp(line, user) == 0)
      return 1;
  }
  return 0;
}

// Large: the same string is measured in every iteration.
size_t total(const char *s, size_t n)
{
  size_t t = 0;
  for(size_t i = 0; i < n; i++)
    t += strlen(s);
  return t;
}

struct header
{
  struct header *next;
  const char *name;
};

struct headers
{
  struct header *head;
};

// An iterator that walks the list from its head to the previous result.
struct header *next_header(struct headers *h, struct header *prev)
{
  struct header *p = h->head;
  if(!prev)
    return p;
  while(p && p != prev)
    p = p->next;
  return p ? p->next : 0;
}

// Large: the iterator is passed its previous result (curl-a15c4a7's
// curl_easy_nextheader); the loop stops when it returns NULL.
int count_headers(struct headers *h)
{
  int n = 0;
  struct header *prev = 0;
  struct header *header;
  while((header = next_header(h, prev)))
  {
    n++;
    prev = header;
  }
  return n;
}
