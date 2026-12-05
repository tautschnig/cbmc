// Clang's grammar is __builtin_bit_cast(type-name, expression), where the
// operand is any expression, including a comma expression. Clang's
// <arm_neon.h> (since LLVM 21) uses casts and shifts as operands, e.g., in
// vcvtah_f32_bf16.

typedef unsigned short uint16_t;
typedef unsigned int uint32_t;

float cast(unsigned short x)
{
  return __builtin_bit_cast(float, (uint32_t)x);
}

float shift(uint32_t x)
{
  return __builtin_bit_cast(float, x << 16);
}

float nested(uint16_t x)
{
  return __builtin_bit_cast(
    float, (uint32_t)(__builtin_bit_cast(uint16_t, x)) << 16);
}

float conditional(int c, uint32_t x, uint32_t y)
{
  return __builtin_bit_cast(float, c ? x : y);
}

float assignment(uint32_t x, uint32_t y)
{
  return __builtin_bit_cast(float, x = y);
}

float comma(uint32_t x, uint32_t y)
{
  return __builtin_bit_cast(float, (void)x, y);
}

uint32_t unary(float f)
{
  return __builtin_bit_cast(uint32_t, -f) + __builtin_bit_cast(uint32_t, f);
}

int main(void)
{
  _Static_assert(
    sizeof(__builtin_bit_cast(float, (uint32_t)1 << 16)) == sizeof(float),
    "the result has the destination type");
  return 0;
}
