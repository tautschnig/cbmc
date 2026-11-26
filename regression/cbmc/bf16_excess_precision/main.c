#include <assert.h>

// GCC evaluates arithmetic on __bf16 in float and keeps the result in float
// (excess precision) until it is converted to __bf16 by an assignment, a cast,
// or as argument or return value.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
volatile __bf16 a = 1.0f, b = 0x1p-8f;
void pf(float x)
{
  assert(x == 0x1.01p+0f);
}
void pb(__bf16 x)
{
  assert((float)x == 0x1.02p+0f);
}
__bf16 rb(void)
{
  return a + b + b;
}
float rf(void)
{
  return a + b;
}
int main(void)
{
  __bf16 c = a + b + b;
  assert((float)c == 0x1.02p+0f);
  __bf16 c2 = (__bf16)(a + b) + b;
  assert((float)c2 == 1.0f);
  __bf16 d = a + b;
  d = d + b;
  assert((float)d == 1.0f);
  float e1 = a + b;
  float e2 = (float)(a + b);
  double e3 = a + b;
  assert(e1 == 0x1.01p+0f && e2 == 0x1.01p+0f && e3 == 0x1.01p+0);
  pf(a + b);
  pb(a + b + b);
  assert((float)rb() == 0x1.02p+0f && rf() == 0x1.01p+0f);
  assert((a + b) != a);
  assert((a + b) > a);
  volatile __bf16 p = 255.0f, q = 0.5f;
  int i = p + q;
  assert(i == 255);
  assert(
    sizeof(a + b) == 2 && sizeof(a + 1) == 2 && sizeof(-a) == 2 &&
    sizeof(a * 2.0f) == 4);
  __bf16 n = -(a + b) - b;
  assert((float)n == -0x1.02p+0f);
  __bf16 m = (a + b) * 2 - 2;
  assert((float)m == 0x1p-7f);
  __bf16 r = 1.0f;
  r += b + b;
  assert((float)r == 0x1.02p+0f);
  return 0;
}
#else
int main(void)
{
  return 0;
}
#endif
