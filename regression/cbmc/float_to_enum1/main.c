#include <assert.h>

// no negative enumerators: GCC and Clang use unsigned int as underlying type
typedef enum
{
  OK,
  FAIL,
  THIRD
} result_t;

// underlying type int
typedef enum
{
  NEG = -1,
  ZERO,
  POS
} signed_t;

result_t to_result(double d)
{
  result_t r = d;
  return r;
}

signed_t to_signed(double d)
{
  signed_t s = d;
  return s;
}

result_t from_long_double(long double d)
{
  return d;
}

int main(void)
{
  long double largs[1] = {1};
  result_t r = largs[0];
  assert(r == FAIL);

  // C11 6.3.1.4p1: the fractional part is discarded
  assert(to_result(2.7) == THIRD);
  assert(to_result(-0.5) == OK);
  assert(to_signed(-1.5) == NEG);
  assert(to_signed(2.9) == 2);
  assert(from_long_double(1.99L) == FAIL);

  float f = 2.5f;
  result_t e = f;
  assert(e == THIRD);
  e = 0.0;
  assert(e == OK);
  return 0;
}
