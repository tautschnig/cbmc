#include <assert.h>
#include <stdint.h>

int arr[10];

// The names of these objects sort before those of the objects that their
// initializers refer to: the values must not depend on the order in which
// objects with static storage duration are initialized.
intptr_t a_difference = (intptr_t)&arr[2] - (intptr_t)arr;
int *a_pointer = &arr[3] - 1;
static const int z_const = 2;
int a_value = z_const + 1;
static const char *const z_string = "abc";
const char *a_string = z_string + 1;
int *a_literal = (int[]){4, 5};

int main(void)
{
  assert(a_difference == 2 * sizeof(int));
  assert(a_pointer == &arr[2]);
  assert(a_value == 3);
  assert(*a_string == 'b');
  assert(a_literal[1] == 5);
  return 0;
}
