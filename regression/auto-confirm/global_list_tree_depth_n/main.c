struct node
{
  int value;
  struct node *next;
};

struct node *items;

// Walks a list that the program has built before the call: the harness
// creates it from the global's pointer tree.
int count_negative(void)
{
  int count = 0;
  for(struct node *p = items; p; p = p->next)
    if(p->value < 0)
      count++;
  return count;
}
