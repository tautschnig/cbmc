#include <stdlib.h>

// A list whose elements are unlinked by a function that gets only the
// element, as rsyslog's imptcp sessions in the first RT pilot: unlinkSess
// reaches the server's list through the session, and every caller frees
// the session (closeSess when asked to, the error path of addSess), but
// that frees the element, not the list's owner. A list unlinked only by a
// function whose callers free the list's owner (the server) still counts
// as removed at the end of its owner's life.

int epoll_wait(int epfd, void *events, int maxevents, int timeout);

struct server;
struct listener
{
  struct server *srv;
};
struct session
{
  struct session *prev, *next;
  struct listener *lstn;
  char *msg;
};
struct record
{
  struct record *next;
  int fd;
};
struct server
{
  struct session *sessions; // negative: unlinked when a session closes
  struct record *history;   // RT-ins: unlinked only when the server ends
  int count;
};

static void destruct_sess(struct session *s)
{
  free(s->msg);
  free(s);
}

static void unlink_sess(struct session *s)
{
  struct server *srv = s->lstn->srv;
  srv->count--;
  if(s->next != NULL)
    s->next->prev = s->prev;
  if(s->prev == NULL)
    srv->sessions = s->next;
  else
    s->prev->next = s->next;
}

static int add_sess(struct listener *lstn, int fd)
{
  struct session *s = calloc(1, sizeof(struct session));
  if(s == NULL)
    return -1;
  s->lstn = lstn;
  struct server *srv = lstn->srv;
  s->next = srv->sessions;
  s->prev = NULL;
  if(srv->sessions != NULL)
    srv->sessions->prev = s;
  srv->sessions = s;
  srv->count++;
  s->msg = malloc(64);
  if(s->msg == NULL)
  {
    unlink_sess(s);
    free(s);
    return -1;
  }
  return 0;
}

static void close_sess(struct session *s, int destruct)
{
  unlink_sess(s);
  if(destruct)
    destruct_sess(s);
}

static void drop_history(struct server *srv)
{
  while(srv->history != NULL)
  {
    struct record *r = srv->history;
    srv->history = r->next;
    free(r);
  }
}

static void server_free(struct server *srv)
{
  drop_history(srv);
  free(srv);
}

struct listener *the_listener;
struct session *ready[16];

int main(void)
{
  char events[64];
  while(epoll_wait(0, events, 16, -1) >= 0)
  {
    add_sess(the_listener, events[0]);
    struct record *r = malloc(sizeof(struct record));
    r->fd = events[0];
    r->next = the_listener->srv->history;
    the_listener->srv->history = r;
    struct session *s = ready[events[1] & 15];
    if(s != NULL)
    {
      close_sess(s, 0);
      destruct_sess(s);
    }
  }
  server_free(the_listener->srv);
  return 0;
}
