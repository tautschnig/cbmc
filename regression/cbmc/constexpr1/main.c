#include <assert.h>

// C23 6.7.2: constexpr objects
constexpr int N = 4;
constexpr double D = 0.5;
struct S
{
  int a, b;
};
constexpr struct S s = {1, 2};
constexpr int arr[3] = {10, 20, 30};

// These names sort before those of the constexpr objects, so in
// __CPROVER_initialize they are initialized first: their values must not
// depend on the order of initialization.
int a_arr[N];
static int a_init = N + 1;
static int a_elem = arr[2] + s.b;
static int *a_ptr = &a_arr[N - 1];
static const int *a_cptr = &N;

int other(void);

int f(int x)
{
  constexpr int M = N + 1;
  // M has automatic storage duration, but its value is a constant expression
  static int local_static = M;
  switch(x)
  {
  case M:
    return local_static;
  case N:
    return sizeof(a_arr);
  }
  return -1;
}

int main(void)
{
  assert(N == 4);
  assert(D == 0.5);
  assert(s.a == 1 && s.b == 2);
  assert(arr[1] == 20);
  assert(a_init == 5);
  assert(a_elem == 32);
  assert(a_ptr == &a_arr[3]);
  assert(*a_cptr == 4);
  assert(f(5) == 5);
  assert(f(4) == 4 * sizeof(int));
  // a constexpr object at file scope has internal linkage (C23 6.2.2p3)
  assert(other() == 42);
  assert(N == 5);
  return 0;
}
