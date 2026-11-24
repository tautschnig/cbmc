// GCC's decimal floating-point types (ISO/IEC TS 18661-2, C23): CBMC knows
// their size and alignment, their constants and negation, and conversions of
// integer constants, but not their arithmetic, comparisons or other
// conversions, which are rejected (see goto-gcc/decimal_float_unsupported).
// Clang does not support decimal floating-point types.
#if defined(__GNUC__) && !defined(__clang__)

struct s32
{
  char c;
  _Decimal32 d;
};
struct s64
{
  char c;
  _Decimal64 d;
};
struct s128
{
  char c;
  _Decimal128 d;
};

_Static_assert(sizeof(_Decimal32) == 4, "");
_Static_assert(sizeof(_Decimal64) == 8, "");
_Static_assert(sizeof(_Decimal128) == 16, "");
_Static_assert(_Alignof(_Decimal32) == 4, "");
_Static_assert(_Alignof(_Decimal64) == 8, "");
_Static_assert(_Alignof(_Decimal128) == 16, "");
_Static_assert(__builtin_offsetof(struct s32, d) == 4, "");
_Static_assert(__builtin_offsetof(struct s64, d) == 8, "");
_Static_assert(__builtin_offsetof(struct s128, d) == 16, "");

_Static_assert(sizeof(1.5df) == 4 && sizeof(1.5DF) == 4, "");
_Static_assert(sizeof(1.5dd) == 8 && sizeof(1.5DD) == 8, "");
_Static_assert(sizeof(1.5dl) == 16 && sizeof(1.5DL) == 16, "");
_Static_assert(__builtin_types_compatible_p(__typeof__(1.5dd), _Decimal64), "");
_Static_assert(!__builtin_types_compatible_p(_Decimal64, double), "");

union u
{
  double d;
  _Decimal64 d64;
};

// mpfr's get_d64.c
static _Decimal64 get_decimal64_zero(int negative)
{
  return negative ? -0.dd : 0.dd;
}

static _Decimal64 get_decimal64_max(int negative)
{
  return negative ? -9.999999999999999E384dd : 9.999999999999999E384dd;
}

_Decimal64 table[4] = {0, 1, -1.5dd, +2.dd};
static _Decimal128 zero128;

int main(void)
{
  union u y;
  y.d64 = get_decimal64_zero(1);
  _Decimal32 x = 1;
  _Decimal64 z = (_Decimal64)'a';
  _Decimal128 w = -zero128;
  // an anonymous union, as in mpfr's configure test
  union
  {
    double d;
    _Decimal64 d64;
  } v;
  v.d64 = 1;
  return __builtin_signbit(y.d64) && __builtin_signbit(get_decimal64_max(1)) &&
         sizeof(x) + sizeof(z) + sizeof(w) == 28;
}

#else

int main(void)
{
  return 0;
}

#endif
