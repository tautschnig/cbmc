struct incomplete;
union incomplete_union;

int array_of_unknown_size(int (*a)[])
{
  if(!a)
    return 0;
  __CPROVER_assert(
    __CPROVER_OBJECT_SIZE(a) >= sizeof(int), "at least one element");
  __CPROVER_assert(
    __CPROVER_OBJECT_SIZE(a) % sizeof(int) == 0, "whole elements");
  __CPROVER_assert(
    __CPROVER_OBJECT_SIZE(a) == sizeof(int), "exactly one element");
  (*a)[0] = 1;
  return (*a)[0];
}

int variable_length_array(int n, int (*a)[n])
{
  if(!a)
    return 0;
  __CPROVER_assert(
    __CPROVER_OBJECT_SIZE(a) >= sizeof(int), "at least one element");
  int *first = (int *)a;
  return first[0];
}

char incomplete_struct(struct incomplete *s)
{
  if(!s)
    return 0;
  char *c = (char *)s;
  __CPROVER_assert(__CPROVER_OBJECT_SIZE(c) >= 1, "at least one byte");
  return c[0];
}

char incomplete_union(union incomplete_union *u)
{
  if(!u)
    return 0;
  char *c = (char *)u;
  __CPROVER_assert(__CPROVER_OBJECT_SIZE(c) >= 1, "at least one byte");
  return c[0];
}

struct holder
{
  int (*a)[];
  struct incomplete *s;
};

int member(struct holder *h)
{
  if(!h || !h->a || !h->s)
    return 0;
  __CPROVER_assert(
    __CPROVER_OBJECT_SIZE(h->a) >= sizeof(int), "at least one element");
  return (*h->a)[0] != *(char *)h->s;
}

int unknown_element_size(int n, int (*a)[][n])
{
  return a != 0;
}
