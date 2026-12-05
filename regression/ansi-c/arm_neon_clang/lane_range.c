#include <arm_neon.h>

int32_t lane(int32x4_t a)
{
  // Clang: error: argument value 4 is outside the valid range [0, 3]
  return vgetq_lane_s32(a, 4);
}

int main(void)
{
  return 0;
}
