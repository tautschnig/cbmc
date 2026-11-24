// C11 6.5.1.1p3 selects the association whose type is compatible with the
// type of the controlling expression, and C11 6.7.2.2p4 makes each enumerated
// type compatible with an implementation-defined integer type. GCC and Clang
// choose unsigned int if no enumerator is negative, int otherwise, a larger
// type if the values do not fit, the smallest fitting type for packed enums,
// and the fixed underlying type (C23 6.7.2.2) if there is one. The integer
// types of the same width (e.g., char, signed char and unsigned char, or long
// and long long) remain distinct. GCC 16 agrees with all of the following,
// GCC 15 and Clang 21 with all but two cases marked below.

// systemd's DECIMAL_STR_FMT (src/shared/tests.h), returning a number
#define DECIMAL(x)                                                             \
  _Generic(                                                                    \
    (x),                                                                       \
    char: 1,                                                                   \
    _Bool: 2,                                                                  \
    unsigned char: 3,                                                          \
    short: 4,                                                                  \
    unsigned short: 5,                                                         \
    int: 6,                                                                    \
    unsigned: 7,                                                               \
    long: 8,                                                                   \
    unsigned long: 9,                                                          \
    long long: 10,                                                             \
    unsigned long long: 11)

// the same associations in reverse order (except for _Bool, which no
// enumerated type is compatible with)
#define REVERSED(x)                                                            \
  _Generic(                                                                    \
    (x),                                                                       \
    unsigned long long: 11,                                                    \
    long long: 10,                                                             \
    unsigned long: 9,                                                          \
    long: 8,                                                                   \
    unsigned: 7,                                                               \
    int: 6,                                                                    \
    unsigned short: 5,                                                         \
    short: 4,                                                                  \
    signed char: 12,                                                           \
    unsigned char: 3,                                                          \
    char: 1)

#define BOTH(x, n) _Static_assert(DECIMAL(x) == (n) && REVERSED(x) == (n), #x)

typedef enum Architecture
{
  ARCHITECTURE_ARM64,
  _ARCHITECTURE_INVALID = -22
} Architecture;

typedef enum State
{
  STATE_A,
  STATE_B
} State;

typedef enum
{
  BIG_POSITIVE = 0x100000000
} BigPositive;

typedef enum
{
  BIG_NEGATIVE = -0x100000000LL
} BigNegative;

typedef enum __attribute__((packed))
{
  PACKED_POSITIVE = 1
} PackedPositive;

typedef enum __attribute__((packed))
{
  PACKED_NEGATIVE = -1
} PackedNegative;

typedef enum __attribute__((packed))
{
  PACKED_SHORT = 300
} PackedShort;

typedef enum : long
{
  FIXED_LONG
} FixedLong;

typedef enum : long long
{
  FIXED_LONG_LONG
} FixedLongLong;

typedef enum : char
{
  FIXED_CHAR
} FixedChar;

typedef enum : unsigned char
{
  FIXED_UNSIGNED_CHAR
} FixedUnsignedChar;

typedef enum : signed char
{
  FIXED_SIGNED_CHAR
} FixedSignedChar;

void f(void)
{
  Architecture a = ARCHITECTURE_ARM64;
  State s = STATE_B;
  BigPositive bp = BIG_POSITIVE;
  BigNegative bn = BIG_NEGATIVE;
  PackedPositive pp = PACKED_POSITIVE;
  PackedNegative pn = PACKED_NEGATIVE;
  PackedShort ps = PACKED_SHORT;
  FixedLong fl = FIXED_LONG;
  FixedLongLong fll = FIXED_LONG_LONG;
  FixedChar fc = FIXED_CHAR;
  FixedUnsignedChar fuc = FIXED_UNSIGNED_CHAR;
  FixedSignedChar fsc = FIXED_SIGNED_CHAR;

  BOTH(a, 6);
  BOTH(s, 7);
#if __SIZEOF_LONG__ == 8
  BOTH(bp, 9);
  BOTH(bn, 8);
#else
  BOTH(bp, 11);
  BOTH(bn, 10);
#endif
  BOTH(pp, 3);
  _Static_assert(REVERSED(pn) == 12, "pn");
  BOTH(ps, 5);
  BOTH(fl, 8);
  BOTH(fll, 10);
  BOTH(fc, 1);
  BOTH(fuc, 3);
  _Static_assert(REVERSED(fsc) == 12, "fsc");

  // lvalue conversion removes qualifiers of the controlling expression
  const State cs = STATE_A;
  BOTH(cs, 7);

  // qualified enumerated types as pointer targets
  const State *csp = &cs;
  _Static_assert(_Generic(csp, const State *: 1, default: 2) == 1, "csp");
  _Static_assert(_Generic(&s, const State *: 1, State *: 2) == 2, "sp");
  _Static_assert(_Generic(&s, unsigned *: 1, default: 2) == 1, "sp");
  // C11 6.7.3p10: identically qualified versions of compatible types are
  // compatible (GCC 16 agrees, GCC 15 and Clang 21 do not)
  _Static_assert(_Generic(csp, const unsigned *: 1, default: 2) == 1, "csp");
  _Static_assert(_Generic(csp, unsigned *: 1, default: 2) == 2, "csp");

  // an integer controlling expression and an enumerated association type
  unsigned u = 0;
  int i = 0;
  long l = 0;
  long long ll = 0;
  _Static_assert(_Generic(u, State: 1, Architecture: 2) == 1, "u");
  _Static_assert(_Generic(i, State: 1, Architecture: 2) == 2, "i");
  _Static_assert(_Generic(l, FixedLong: 1, default: 2) == 1, "l");
  _Static_assert(_Generic(ll, FixedLong: 1, default: 2) == 2, "ll");
  _Static_assert(_Generic(ll, FixedLongLong: 1, default: 2) == 1, "ll");
  _Static_assert(_Generic(fl, FixedLong: 1, long long: 2) == 1, "fl");
  _Static_assert(_Generic(fll, FixedLong: 1, long long: 2) == 2, "fll");

  // two enumerated types are not compatible, even with the same compatible
  // integer type
  _Static_assert(_Generic(s, Architecture: 1, default: 2) == 2, "enum");

  // __builtin_types_compatible_p uses the same rules
  _Static_assert(__builtin_types_compatible_p(State, unsigned), "");
  _Static_assert(
    __builtin_types_compatible_p(const State *, const State *), "");
  _Static_assert(!__builtin_types_compatible_p(State, int), "");
  _Static_assert(__builtin_types_compatible_p(FixedLong, long), "");
  _Static_assert(!__builtin_types_compatible_p(FixedLong, long long), "");
  _Static_assert(!__builtin_types_compatible_p(FixedLongLong, long), "");
  _Static_assert(__builtin_types_compatible_p(FixedChar, char), "");
  _Static_assert(!__builtin_types_compatible_p(FixedChar, signed char), "");
  _Static_assert(!__builtin_types_compatible_p(FixedChar, unsigned char), "");
}

int main(void)
{
  return 0;
}
