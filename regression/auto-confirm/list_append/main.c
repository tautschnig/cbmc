#include <stdlib.h>

struct node
{
  int value;
  struct node *next;
};

int read_item(void);

// Appends at the tail by walking the list from its head.
static struct node *append(struct node *head, int value)
{
  struct node *n = malloc(sizeof(struct node));
  if(!n)
    return head;
  n->value = value;
  n->next = NULL;
  if(!head)
    return n;
  struct node *last = head;
  while(last->next)
    last = last->next;
  last->next = n;
  return head;
}

struct node *read_list(void)
{
  struct node *head = NULL;
  int item;
  while((item = read_item()) >= 0)
    head = append(head, item);
  return head;
}
