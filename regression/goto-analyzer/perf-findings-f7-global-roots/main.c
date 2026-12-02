// Collections rooted at globals (round 4): summaries name a path rooted at a
// global the same in every function.

#include <stdlib.h>
#include <string.h>

struct node
{
  const char *name;
  struct node *next;
};

// binutils' objcopy (--redefine-sym, before 0f65a5d): each addition checks
// the whole list for duplicates and appends at its end.
static struct node *redefines;

static void redefine_append(const char *name)
{
  struct node **p;
  struct node *n;
  for(p = &redefines; (n = *p) != NULL; p = &n->next)
    if(strcmp(name, n->name) == 0)
      abort();
  n = malloc(sizeof(struct node));
  if(n == NULL)
    abort();
  n->name = name;
  n->next = NULL;
  *p = n;
}

void read_redefines(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
    redefine_append(names[i]);
}

// coreutils' sort (before 8aed6ea): temporary files are prepended, and
// each merge removes the oldest ones, which are at the end of the list.
static struct node *temps;

static void create_temp(const char *name)
{
  struct node *n = malloc(sizeof(struct node));
  if(n == NULL)
    abort();
  n->name = name;
  n->next = temps;
  temps = n;
}

static void remove_temp(const char *name)
{
  struct node **p;
  struct node *n;
  for(p = &temps; (n = *p) != NULL; p = &n->next)
    if(n->name == name)
    {
      *p = n->next;
      free(n);
      break;
    }
}

void merge_all(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
  {
    create_temp(names[i]);
    remove_temp(names[i / 2]);
  }
}

// Negative: the list is emptied in every iteration.
static struct node *batch;

static void batch_add(const char *name)
{
  struct node **p;
  for(p = &batch; *p != NULL; p = &(*p)->next)
    ;
  struct node *n = malloc(sizeof(struct node));
  if(n == NULL)
    abort();
  n->name = name;
  n->next = NULL;
  *p = n;
}

static void batch_clear(void)
{
  batch = NULL;
}

void run_batches(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
  {
    batch_add(names[i]);
    batch_clear();
  }
}

// Negative: a global list that the loop only searches (F6 territory, not
// an accumulation).
static struct node *table;

static int lookup(const char *name)
{
  for(struct node *n = table; n != NULL; n = n->next)
    if(strcmp(n->name, name) == 0)
      return 1;
  return 0;
}

int count_known(const char **names, int count)
{
  int known = 0;
  for(int i = 0; i < count; ++i)
    known += lookup(names[i]);
  return known;
}

// Facts about a global are lifted through at most two calls
// (perf_max_global_depth): a loop that reaches the growth through two calls
// is a candidate, one that needs three is not.
static struct node *deep;

static void deep_add(const char *name)
{
  struct node **p;
  for(p = &deep; *p != NULL; p = &(*p)->next)
    ;
  struct node *n = malloc(sizeof(struct node));
  if(n == NULL)
    abort();
  n->name = name;
  n->next = NULL;
  *p = n;
}

static void deep1(const char *name)
{
  deep_add(name);
}

static void deep2(const char *name)
{
  deep1(name);
}

static void deep3(const char *name)
{
  deep2(name);
}

void add_shallow(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
    deep2(names[i]);
}

void add_deep(const char **names, int count)
{
  for(int i = 0; i < count; ++i)
    deep3(names[i]);
}
