#include <assert.h>

// libgcc's decimal rounding-mode functions, as used by libdfp
void __dfp_set_round(int);
int __dfp_get_round(void);

int main(void)
{
#if defined(__GNUC__) && !defined(__clang__)
  _Decimal64 one = 1, three = 3;
  // 1/3 = 0.3333333333333333 (16 digits), rounded up in the last digit
  __dfp_set_round(2);
  assert(one / three == 0.3333333333333334DD);
  __dfp_set_round(0);
  assert(one / three == 0.3333333333333333DD);
  assert(__dfp_get_round() == 0);
#endif
  return 0;
}
