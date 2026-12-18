#include <stdlib.h>

// Removal through a local that holds a node's link (dnsmasq's mark_servers:
// `next = serv->next; ... *up = next;`), and a list reached from a request
// object passed as a parameter (nginx's r->headers_out.headers).

int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
void retire(void *server);

struct server
{
  struct server *next;
  int flags;
};
struct daemon_state
{
  struct server *local_domains; // negative: emptied before each refill
};
struct daemon_state *daemon_state;

struct header
{
  struct header *next;
};
struct headers
{
  struct header *first;
};
struct http_request
{
  struct headers headers_out; // negative: lives as long as the request
};

static void mark_servers(int flag)
{
  struct server *serv, *next, **up;
  for(serv = daemon_state->local_domains, up = &daemon_state->local_domains;
      serv != NULL;
      serv = next)
  {
    next = serv->next;
    if(serv->flags & flag)
    {
      *up = next;
      retire(serv);
    }
    else
      up = &serv->next;
  }
}

static void add_server(int flags)
{
  struct server *s = malloc(sizeof(struct server));
  s->flags = flags;
  s->next = daemon_state->local_domains;
  daemon_state->local_domains = s;
}

static void add_header(struct http_request *r)
{
  struct header *h = malloc(sizeof(struct header));
  h->next = r->headers_out.first;
  r->headers_out.first = h;
}

static void handle_request(struct http_request *r)
{
  add_header(r);
}

static void on_message(int fd)
{
  mark_servers(1);
  add_server(1);
  struct http_request *r = calloc(1, sizeof(struct http_request));
  handle_request(r);
}

int main(void)
{
  daemon_state = calloc(1, sizeof(struct daemon_state));
  event_add_handler(0, on_message);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
