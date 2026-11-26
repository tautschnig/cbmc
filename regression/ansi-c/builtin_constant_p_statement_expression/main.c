#include <stdint.h>

// systemd's INDEX_TO_MASK (src/basic/bitfield.h), which
// src/test/test-bitfield.c checks with
// assert_cc(__builtin_constant_p(INDEX_TO_MASK(uint8_t, 1)))
#define INDEX_TO_MASK(type, i)                                                 \
  ({                                                                           \
    _Static_assert(sizeof(type) <= sizeof(unsigned long long), "");            \
    __builtin_choose_expr(__builtin_constant_p(i), ((type)1) << (i), (type)0); \
  })

int main(void)
{
#ifdef __GNUC__
  int v = 1;

  // GCC and Clang evaluate a statement expression that consists of just its
  // value, possibly preceded by static assertions or empty statements, like
  // that value
  _Static_assert(__builtin_constant_p(INDEX_TO_MASK(uint8_t, 1)), "");
  _Static_assert(__builtin_constant_p(({ 2; })), "");
  _Static_assert(__builtin_constant_p(({ 1 + 1; })), "");
  _Static_assert(
    __builtin_constant_p(({
      _Static_assert(1, "");
      2;
    })),
    "");
  _Static_assert(
    __builtin_constant_p(({
      ;
      2;
    })),
    "");
  _Static_assert(__builtin_constant_p(({ ({ 2; }); })), "");
  _Static_assert(__builtin_constant_p(({ 2; }) + 1), "");
  _Static_assert(__builtin_constant_p(1 ? ({ 2; }) : v), "");
  _Static_assert(__builtin_constant_p(({ 2.0; })), "");

  // a value that is not constant, or statements with side effects
  _Static_assert(!__builtin_constant_p(({ v; })), "");
  _Static_assert(
    !__builtin_constant_p(({
      v++;
      2;
    })),
    "");
  _Static_assert(
    !__builtin_constant_p(({
      v = 2;
      2;
    })),
    "");
  _Static_assert(
    !__builtin_constant_p(({
      int y = 1;
      y;
    })),
    "");

#  ifndef __clang__
  // GCC (but not Clang) yields 0 for any other statement
  _Static_assert(
    !__builtin_constant_p(({
      (void)0;
      2;
    })),
    "");
  _Static_assert(
    !__builtin_constant_p(({
      int y;
      2;
    })),
    "");
#  endif
#endif
  return 0;
}
