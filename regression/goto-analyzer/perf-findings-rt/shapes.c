#include <stdlib.h>

// False shapes found in the pilot: a doubly-linked list whose first link
// member is prev (dovecot's DLLIST), a list of a request object (httpd's
// request_rec), and a pool allocation made once behind a null test (samba's
// tevent signal state).

typedef struct apr_pool_t apr_pool_t;
void *apr_palloc(apr_pool_t *p, unsigned long size);
int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);

struct client
{
  struct client *prev, *next;
  int fd;
};
struct client *clients; // negative: removed when the client goes

struct request
{
  struct note *notes; // negative: a list of a request object
  int id;
};
struct note
{
  struct note *next;
};

struct state
{
  int *slots;
};
struct state *the_state;
apr_pool_t *global_pool;

static void client_add(struct client *c)
{
  c->prev = NULL;
  c->next = clients;
  if(clients != NULL)
    clients->prev = c;
  clients = c;
}

static void client_remove(struct client *c)
{
  if(c->prev != NULL)
    c->prev->next = c->next;
  else if(clients == c)
    clients = c->next;
  if(c->next != NULL)
    c->next->prev = c->prev;
}

static void annotate(struct request *r)
{
  struct note *n = malloc(sizeof(struct note));
  n->next = r->notes;
  r->notes = n;
}

static void on_event(int fd)
{
  struct client *c = malloc(sizeof(struct client));
  c->fd = fd;
  client_add(c);
  if(fd > 3)
    client_remove(c);
  struct request req = {NULL, fd};
  annotate(&req);
  if(the_state->slots == NULL)
    the_state->slots = apr_palloc(global_pool, 64 * sizeof(int));
}

int main(void)
{
  the_state = calloc(1, sizeof(struct state));
  event_add_handler(0, on_event);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
