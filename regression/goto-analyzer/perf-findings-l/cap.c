#include <sys/socket.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int epoll_wait(int epfd, void *events, int maxevents, int timeout);

// L-cap: a worst-case path buffer per input line, filled from the input
struct entry
{
  char path[4096];
  int mode;
  struct entry *next;
};

// L-cap of an input buffer: 32 KiB read buffer inline per connection
struct client
{
  int fd;
  char buffer[32768];
  struct client *next;
};

// set once: few instances
struct identity
{
  char hostname[256];
  int port;
};

// only string literals stored: a fixed text
struct banner
{
  char text[512];
  struct banner *next;
};

// reserve to maximum: the URL of each request gets 8 KiB
struct request
{
  char *url;
  int length;
  struct request *next;
};

// allocated to fit: not reserved
struct name
{
  char *value;
  struct name *next;
};

struct entry *entries;
struct client *clients;
struct identity *identity;
struct banner *banners;
struct request *requests;
struct name *names;

void read_entries(FILE *f)
{
  char line[4096];
  while(fgets(line, sizeof(line), f) != NULL)
  {
    struct entry *e = malloc(sizeof(struct entry));
    strcpy(e->path, line);
    e->next = entries;
    entries = e;
    struct banner *b = malloc(sizeof(struct banner));
    strcpy(b->text, "welcome");
    b->next = banners;
    banners = b;
    struct name *n = malloc(sizeof(struct name));
    n->value = malloc(strlen(line) + 1);
    strcpy(n->value, line);
    n->next = names;
    names = n;
  }
}

void on_request(int fd, const char *url)
{
  struct request *r = malloc(sizeof(struct request));
  r->url = malloc(8192);
  strcpy(r->url, url);
  r->next = requests;
  requests = r;
}

void accept_client(int fd)
{
  struct client *c = malloc(sizeof(struct client));
  c->fd = fd;
  recv(fd, c->buffer, sizeof(c->buffer), 0);
  c->next = clients;
  clients = c;
}

int main(int argc, char **argv)
{
  identity = malloc(sizeof(struct identity));
  gethostname(identity->hostname, sizeof(identity->hostname));
  read_entries(stdin);
  char events[64];
  for(;;)
  {
    int n = epoll_wait(3, events, 8, -1);
    for(int i = 0; i < n; ++i)
    {
      accept_client(i);
      on_request(i, argv[1]);
    }
  }
  return 0;
}
