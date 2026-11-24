#include <assert.h>

#ifndef __GNUC__
#  define __attribute__(x)
#endif

enum e
{
  E_A,
  E_B,
  E_C
};

typedef unsigned short ushort_t;

// The colon after the tag begins an enum type specifier (C23 6.7.2.2) when a
// type follows.
enum f : unsigned char
{
  F_A,
  F_B
};
enum g : ushort_t
{
  G_A
};
enum h : long long
{
  H_A = 1
};
enum : short
{
  ANON_A
};
enum __attribute__((unused)) p : unsigned char
{
  P_A
};

// Otherwise, it is the colon of a bit-field.
struct s
{
  enum e named : 2;
  enum e : 2;
  enum e : (1 + 1);
  enum e : E_C;
  enum e : sizeof(char);
  int i;
};

int main(void)
{
  enum e x = E_B;
  int c = x == E_B;

  // ... or of a generic association.
  assert(_Generic(x, enum e: 1, default: 0));
  assert(_Generic(x, int: 0, enum e: 1));
  assert(_Generic(x, enum e: x, default: 0) == E_B);
  assert(_Generic(x, enum e: (int)E_C, default: 0) == E_C);
  assert(_Generic(x, enum e: c ? E_C : E_A, default: E_B) == E_C);
  assert(_Generic(x, const enum e: 0, enum e: 1));
  assert(_Generic(x, enum e: sizeof(enum e), default: 0) == sizeof(enum e));
  assert(_Generic((enum f)F_B, enum f: 1, default: 0));

  enum e y = c ? (enum e)E_C : (enum e)E_A;
  assert(y == E_C);
  switch(y)
  {
  case(enum e)E_C:
    y = E_A;
    break;
  default:
    assert(0);
  }
  assert(y == E_A);

  struct s v;
  v.named = E_B;
  assert(v.named == E_B);
  assert(sizeof(enum f) == 1);
  assert(sizeof(enum g) == sizeof(unsigned short));
  assert(sizeof(enum h) == sizeof(long long));
  assert(sizeof(enum p) == 1);
  return 0;
}
