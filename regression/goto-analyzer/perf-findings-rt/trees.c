#include <stdlib.h>

// A balanced tree as the Linux kernel's and keepalived's rbtree: nodes are
// embedded, rb_add links a node under the root, rb_erase relinks the
// children of the removed node. The events tree is emptied per request by
// rb_erase through a pointer reached from a local whose source is not
// known; the timers tree is only filled.

struct rb_node
{
  struct rb_node *left, *right;
};
struct rb_root
{
  struct rb_node *rb_node;
};
struct master
{
  struct rb_root events; // negative: rb_erase per request
  struct rb_root timers; // RT-ins: never erased
};
struct event
{
  struct rb_node n;
  struct master *master;
};
struct master *the_master;
int event_add_handler(int fd, void (*handler)(int));
int epoll_wait(int epfd, void *events, int maxevents, int timeout);
struct master *master_of(int fd);

static void rb_add(struct rb_node *n, struct rb_root *root)
{
  n->left = root->rb_node;
  root->rb_node = n;
}

static void
rb_change_child(struct rb_node *old, struct rb_node *n, struct rb_root *root)
{
  n->right = root->rb_node;
  root->rb_node = n;
}

static void rb_erase(struct rb_node *n, struct rb_root *root)
{
  if(n->left != NULL)
    rb_change_child(n, n->left, root);
}

static void cancel(int fd, struct event *e)
{
  struct master *m = master_of(fd);
  rb_erase(&e->n, &m->events);
}

static void on_request(int fd)
{
  struct event *e = malloc(sizeof(struct event));
  rb_add(&e->n, &the_master->events);
  struct event *t = malloc(sizeof(struct event));
  rb_add(&t->n, &the_master->timers);
  cancel(fd, e);
}

int main(void)
{
  the_master = calloc(1, sizeof(struct master));
  event_add_handler(0, on_request);
  char events[64];
  while(epoll_wait(0, events, 1, -1) >= 0)
  {
  }
  return 0;
}
