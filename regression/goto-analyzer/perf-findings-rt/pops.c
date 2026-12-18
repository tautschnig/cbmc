#include <stdlib.h>

// Pops of a list's head that the first RT pilot did not see: through a
// function that frees its argument and returns the node's next link
// (xmotd's `msgslist = freeMessage(msgslist)`), and through a local that
// holds the head (dovecot's hash.c free list, `node = table->free_nodes;
// table->free_nodes = node->next`).

int epoll_wait(int epfd, void *events, int maxevents, int timeout);
void XtAddCallback(void *w, const char *name, void (*f)(void *), void *d);

typedef struct messagerec
{
  struct messagerec *next;
  char *file;
} *messageptr;

messageptr msgslist; // negative: popped by the next button
messageptr history;  // RT-ins: walked, but nothing frees its nodes

messageptr freeMessage(messageptr msglist)
{
  messageptr oldmsg = msglist;
  msglist = msglist->next;
  free(oldmsg->file);
  free(oldmsg);
  return msglist;
}

messageptr nextMessage(messageptr msglist)
{
  return msglist->next;
}

static void newMessage(const char *name)
{
  messageptr m = malloc(sizeof(struct messagerec));
  m->file = NULL;
  m->next = msgslist;
  msgslist = m;
  messageptr h = malloc(sizeof(struct messagerec));
  h->file = NULL;
  h->next = history;
  history = h;
}

static void next_button(void *data)
{
  // the next message: free the current one
  msgslist = freeMessage(msgslist);
  // walk the history without freeing
  history = nextMessage(history);
}

// dovecot's hash table nodes: a free list
struct hash_node
{
  struct hash_node *next;
  void *key;
};
struct hash_table
{
  struct hash_node *free_nodes; // negative: popped through a local
};
struct hash_table *the_table;

static void hash_put_node(struct hash_node *node)
{
  node->next = the_table->free_nodes;
  the_table->free_nodes = node;
}

static struct hash_node *hash_get_node(void)
{
  struct hash_node *node = the_table->free_nodes;
  if(node == NULL)
    return malloc(sizeof(struct hash_node));
  the_table->free_nodes = node->next;
  return node;
}

int main(void)
{
  the_table = calloc(1, sizeof(struct hash_table));
  XtAddCallback(0, "callback", next_button, 0);
  char events[64];
  while(epoll_wait(0, events, 16, -1) >= 0)
  {
    newMessage(events);
    struct hash_node *n = hash_get_node();
    hash_put_node(n);
  }
  return 0;
}
