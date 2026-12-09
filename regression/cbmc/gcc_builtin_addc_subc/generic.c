#include <assert.h>
#include <stdint.h>

// The way AWS-LC's crypto/internal.h uses the built-ins: one of them is
// selected by the type of an operand
#define GENERIC_ADDC(x, y, carry, out_carry)                                   \
  (_Generic(                                                                   \
    (x),                                                                       \
    unsigned: __builtin_addc,                                                  \
    unsigned long: __builtin_addcl,                                            \
    unsigned long long: __builtin_addcll))((x), (y), (carry), (out_carry))

#define GENERIC_SUBC(x, y, borrow, out_borrow)                                 \
  (_Generic(                                                                   \
    (x),                                                                       \
    unsigned: __builtin_subc,                                                  \
    unsigned long: __builtin_subcl,                                            \
    unsigned long long: __builtin_subcll))((x), (y), (borrow), (out_borrow))

uint32_t nondet_uint32(void);
uint64_t nondet_uint64(void);

int main(void)
{
  // compare with implementations that do not use the built-ins
  uint32_t x = nondet_uint32();
  uint32_t y = nondet_uint32();
  uint32_t carry = nondet_uint32() & 1u;
  uint32_t out;
  uint64_t wide = (uint64_t)x + y + carry;
  assert(GENERIC_ADDC(x, y, carry, &out) == (uint32_t)wide);
  assert(out == (uint32_t)(wide >> 32));
  assert(GENERIC_SUBC(x, y, carry, &out) == x - y - carry);
  assert(out == ((x < y) | ((x == y) & carry)));

  uint64_t a = nondet_uint64();
  uint64_t b = nondet_uint64();
  uint64_t borrow = nondet_uint64() & 1u;
  uint64_t out64;
  uint64_t sum = a + borrow;
  uint64_t sum_carry = sum < borrow;
  sum += b;
  sum_carry += sum < b;
  assert(GENERIC_ADDC(a, b, borrow, &out64) == sum);
  assert(out64 == sum_carry);
  assert(GENERIC_SUBC(a, b, borrow, &out64) == a - b - borrow);
  assert(out64 == ((a < b) | ((a == b) & borrow)));

  return 0;
}
