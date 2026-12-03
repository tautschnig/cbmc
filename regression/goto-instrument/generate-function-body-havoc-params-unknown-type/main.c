#include <assert.h>

struct opaque;

void through_void(void *p);
void through_opaque(struct opaque *p);
void through_array(int (*p)[]);
void through_const_void(const void *p);

int main()
{
  char c[4] = {1, 2, 3, 4};
  through_void(c + 1);
  assert(c[0] == 1);
  assert(c[3] == 4);

  int i = 0;
  through_opaque((struct opaque *)&i);
  assert(i == 0);

  int a[2] = {5, 6};
  through_array(&a);
  assert(a[1] == 6);

  int j = 7;
  through_const_void(&j);
  assert(j == 7);

  return 0;
}
