#include <stdlib.h>

// Inner loops and growths on paths that leave the loop run once.
struct node
{
  struct node *up;
};

void forget(int *history);
int step(struct node **n);
int policy;

// Negative: the inner loop over up_counter is on the path that returns or
// aborts (as texinfo's forward_move_node_structure).
int forward(struct node *n, int *history)
{
  int up_counter = 0;
  while(1)
  {
    if(n->up)
    {
      n = n->up;
      up_counter++;
      if(step(&n))
        return 0;
    }
    else
    {
      for(int i = 0; i < up_counter; i++)
        forget(history);
      switch(policy)
      {
      case 0:
        return 1;
      case 1:
        return 0;
      default:
        abort();
      }
    }
  }
}

// Positive: the inner loop repeats.
int collect(int *items, const int *values, int n)
{
  int count = 0;
  for(int k = 0; k < n; ++k)
  {
    int duplicate = 0;
    for(int i = 0; i < count; i++)
      if(items[i] == values[k])
        duplicate = 1;
    if(!duplicate)
      items[count++] = values[k];
  }
  return count;
}

struct set
{
  int *items;
  int size;
};

static int set_find(struct set *s, int x)
{
  for(int i = 0; i < s->size; ++i)
    if(s->items[i] == x)
      return 1;
  return 0;
}

static void set_add(struct set *s, int x)
{
  if(!set_find(s, x))
    s->items[s->size++] = x;
}

// Negative: the growth is followed by exit().
void check_all(struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
  {
    if(v[i] < 0)
    {
      set_add(s, v[i]);
      exit(1);
    }
    set_find(s, v[i]);
  }
}

// Positive: the same without exit().
void add_all(struct set *s, const int *v, int n)
{
  for(int i = 0; i < n; ++i)
    set_add(s, v[i]);
}
