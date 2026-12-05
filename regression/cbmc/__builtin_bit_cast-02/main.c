#include <assert.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
// Clang's <arm_neon.h> converts a bfloat16 value to float this way
// (vcvtah_f32_bf16), with a cast and a shift as operands of
// __builtin_bit_cast.
static float bf16_to_float(uint16_t bf16)
{
  return __builtin_bit_cast(
    float, (uint32_t)(__builtin_bit_cast(uint16_t, bf16)) << 16);
}
#endif

int main()
{
#if defined(__GNUC__) || defined(__clang__)
  // 0x3fc0 is the bfloat16 representation of 1.5
  assert(bf16_to_float(0x3fc0) == 1.5f);
  assert(__builtin_bit_cast(float, (uint32_t)0x3fc0 << 16) == 1.5f);
  assert(__builtin_bit_cast(uint32_t, -1.5f) == 0xbfc00000u);

  // a comma expression: the value is that of the right operand
  uint32_t x = 0, y = 0x3fc00000u;
  assert(__builtin_bit_cast(float, (void)x, y) == 1.5f);
  assert(__builtin_bit_cast(float, x = y) == 1.5f);
  assert(x == y);

  // an array operand is not converted to a pointer
  uint8_t bytes[4] = {0, 0, 0xc0, 0x3f};
  assert(__builtin_bit_cast(float, bytes) == 1.5f);
#endif
  return 0;
}
