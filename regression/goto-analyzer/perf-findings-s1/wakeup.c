#include <sys/eventfd.h>

#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

struct queue
{
  int wake[2];
  int efd;
  int notify_fd;
  int items[1024];
  size_t count;
};

void queue_setup(struct queue *q)
{
  pipe(q->wake);
  q->efd = eventfd(0, 0);
}

// one byte into the wake-up pipe
static void kick(struct queue *q)
{
  write(q->wake[1], "x", 1);
}

// a wake-up per item
void push_all(struct queue *q, const int *items, size_t n)
{
  for(size_t i = 0; i < n; i++)
  {
    q->items[q->count++ % 1024] = items[i];
    kick(q);
  }
}

// an eventfd counter per item
void signal_all(struct queue *q, size_t n)
{
  uint64_t one = 1;
  for(size_t i = 0; i < n; i++)
    write(q->efd, &one, sizeof one);
}

// a descriptor of unknown origin, named for notifying
void notify_all(struct queue *q, size_t n)
{
  for(size_t i = 0; i < n; i++)
    write(q->notify_fd, "", 1);
}

// drain the wake-up pipe
void drain(struct queue *q)
{
  char buffer[64];
  while(read(q->wake[0], buffer, sizeof buffer) > 0)
    ;
}
