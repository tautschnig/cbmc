#include <assert.h>

struct inner
{
  int a;
  unsigned char b[3];
};

struct s
{
  int n;
  int arr[4];
  _Bool flags[2];
  struct inner in[2];
  struct s *next;
  int *ptrs[2];
};

void f(struct s *p, char buf[8], int matrix[2][3])
{
  if(!p)
    return;
  // array elements are independent nondet values
  assert(p->arr[0] == p->arr[1]);
  assert(p->in[0].b[2] != 7);
  // _Bool elements are 0 or 1
  assert(p->flags[1] == 0 || p->flags[1] == 1);
  // pointer elements are null or point to separate objects
  if(p->ptrs[0] && p->ptrs[1])
    assert(p->ptrs[0] != p->ptrs[1]);
  assert(p->ptrs[0] != 0);
  assert(buf[7] != 'x');
  assert(matrix[1][2] != 42);
  if(p->next)
    assert(p->next->arr[3] != p->arr[3]);
}
