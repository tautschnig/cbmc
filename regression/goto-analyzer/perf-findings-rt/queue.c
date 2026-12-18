#include <stdlib.h>
#include <string.h>

// A queue whose handle has a head and a tail member (FRR's pceplib
// pcep_utils_queue.c): enqueue appends at the tail (and sets the head when
// the queue is empty, `handle->head = handle->tail = new_node`), dequeue
// unlinks the head. The two members are one container.

int epoll_wait(int epfd, void *events, int maxevents, int timeout);

typedef struct queue_node_
{
  struct queue_node_ *next_node;
  void *data;
} queue_node;

typedef struct queue_handle_
{
  queue_node *head;
  queue_node *tail;
  unsigned num_entries;
} queue_handle;

queue_handle *events_queue; // negative: dequeued per event

// a log with a first and a last member that nothing unlinks
struct record
{
  struct record *next;
  int fd;
};
struct log
{
  struct record *first;
  struct record *last;
};
struct log *the_log; // RT-ins: only appended to

queue_node *queue_enqueue(queue_handle *handle, void *data)
{
  queue_node *new_node = malloc(sizeof(queue_node));
  memset(new_node, 0, sizeof(queue_node));
  new_node->data = data;
  new_node->next_node = NULL;
  handle->num_entries++;
  if(handle->head == NULL)
    handle->head = handle->tail = new_node;
  else
  {
    handle->tail->next_node = new_node;
    handle->tail = new_node;
  }
  return new_node;
}

void *queue_dequeue(queue_handle *handle)
{
  if(handle->head == NULL)
    return NULL;
  void *node_data = handle->head->data;
  queue_node *node = handle->head;
  handle->num_entries--;
  if(handle->head == handle->tail)
    handle->head = handle->tail = NULL;
  else
    handle->head = node->next_node;
  free(node);
  return node_data;
}

static void log_append(struct log *l, int fd)
{
  struct record *r = malloc(sizeof(struct record));
  r->fd = fd;
  r->next = NULL;
  if(l->first == NULL)
    l->first = l->last = r;
  else
  {
    l->last->next = r;
    l->last = r;
  }
}

int main(void)
{
  events_queue = calloc(1, sizeof(queue_handle));
  the_log = calloc(1, sizeof(struct log));
  char events[64];
  while(epoll_wait(0, events, 16, -1) >= 0)
  {
    queue_enqueue(events_queue, events);
    log_append(the_log, events[0]);
    while(queue_dequeue(events_queue) != NULL)
    {
    }
  }
  return 0;
}
