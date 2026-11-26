#include <stdlib.h>

struct task
{
  int function;
  int argument;
};

struct queue
{
  struct task *tasks;
  int tail;
};

int main()
{
  struct queue *q = malloc(sizeof(struct queue));
  if(!q)
    return 0;
  q->tasks = malloc(4 * sizeof(struct task));
  if(!q->tasks)
    return 0;
  q->tail = 0;
  while(q->tail < 4)
    // clang-format off
    __CPROVER_loop_invariant(0 <= q->tail && q->tail <= 4)
    // clang-format on
    {
      q->tasks[q->tail].function = 1;
      q->tasks[q->tail].argument = 2;
      q->tail++;
    }
  return 0;
}
