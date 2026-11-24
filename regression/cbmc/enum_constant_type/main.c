#include <assert.h>
#include <limits.h>
#include <stdint.h>

// CBMC's _Generic does not distinguish long and long long, hence T lists only
// one of them. Whether a constant has an enumerated type we test with a
// typedef name for the enumerated type.
#define T(x)                                                                   \
  _Generic((x), int: 1, unsigned int: 2, long: 3, unsigned long: 4, default: 9)

// C23 6.7.2.2: "the enumerated type, for an enumeration with fixed
// underlying type", also within the enumerator list
enum flags : uint8_t;
typedef enum flags flags_t;

enum flags : uint8_t
{
  F_A = 1,
  F_B = 2,
  F_C = sizeof(F_A),
  F_D = _Generic(F_A, flags_t: 10, default: 20),
  F_E = F_B,
  F_F = F_B | F_A
};

enum : short
{
  AN_A,
  AN_B = sizeof(AN_A)
};

// Without fixed underlying type, within the enumerator list: int, if the
// value is representable as int; otherwise the type of the given value, or
// that of the previous constant, if needed made wider (C23 6.7.2.2, GCC). Once
// the list is complete: int if all values are representable as int, otherwise
// the enumerated type.
enum small
{
  S_A,
  S_B = 5,
  S_C = _Generic(S_B, int: 30, default: 40)
};

enum big
{
  B_A = 0x100000000,
  B_B = T(B_A),
  B_C
};
typedef enum big big_t;

enum wrap
{
  W_A = INT_MAX,
  W_B,
  W_C = T(W_B)
};
typedef enum wrap wrap_t;

enum p8
{
  P8_A = 0x7fffffff,
  P8_B,
  P8_C = P8_B * 2
};

enum neg
{
  N_A = -1,
  N_B = UINT_MAX
};
typedef enum neg neg_t;

enum uns
{
  U_A = 0x80000000,
  U_B = T(U_A)
};
typedef enum uns uns_t;

enum p2
{
  P2_A = 5UL,
  P2_A_T = T(P2_A),
  P2_B = 0x80000000L,
  P2_B_T = T(P2_B)
};

enum q2
{
  Q2_A = B_A,
  Q2_B,
  Q2_B_T = T(Q2_B)
};

enum other
{
  O_A = F_B,
  O_B = (enum flags)3,
  O_C = AN_B
};

int main(void)
{
  // fixed underlying type: the enumerated type
  assert(_Generic(F_B, flags_t: 1, default: 0));
  assert(F_C == 1 && F_D == 10 && F_E == 2 && F_F == 3);
  assert(sizeof(F_A) == 1);
  assert(AN_B == sizeof(short));
  assert(sizeof(AN_A) == sizeof(short));

  // without fixed underlying type
  assert(S_C == 30 && T(S_A) == 1);
  assert(B_B == 3); // long while processing the list
  assert(sizeof(B_A) == 8);
  assert(_Generic(B_A, big_t: 1, default: 0));
  assert(W_C == 3);
  assert(_Generic(W_A, wrap_t: 1, default: 0));
  assert(P8_C == 0x100000000L);
  assert(sizeof(N_A) == 8);
  assert(_Generic(N_A, neg_t: 1, default: 0));
  assert(U_B == 2);
  assert(_Generic(U_A, uns_t: 1, default: 0));
  assert(P2_A_T == 1 && P2_B_T == 3);
  assert(Q2_B_T == 4);
  assert(O_A == 2 && O_B == 3 && O_C == sizeof(short));
  assert(T(O_A) == 1);
  return 0;
}
