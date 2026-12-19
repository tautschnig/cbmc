#include "abi.h"

#include <stdlib.h>

struct handle *handles;
static struct station *stations;

// the library's interface takes and returns struct handle
struct handle *handle_open(long id)
{
  struct handle *h = malloc(sizeof(struct handle));
  h->id = id;
  h->next = handles;
  handles = h;
  return h;
}

// struct station only inside the library
void station_seen(long when)
{
  struct station *s = malloc(sizeof(struct station));
  s->first_seen = when;
  s->next = stations;
  stations = s;
}
