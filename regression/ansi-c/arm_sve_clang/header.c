#include <arm_sve.h>

svint32_t add(svint32_t a, svint32_t b)
{
  return svadd_s32_x(svptrue_b32(), a, b);
}

svint8_t second(svint8x2_t pair)
{
  return svget2_s8(pair, 1);
}

int main(void)
{
  return 0;
}
