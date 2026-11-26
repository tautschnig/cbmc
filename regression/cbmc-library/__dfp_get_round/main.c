#include <assert.h>

// libgcc's decimal rounding-mode functions, as used by libdfp
void __dfp_set_round(int);
int __dfp_get_round(void);

int main(void)
{
  // round to nearest, ties to even, by default
  assert(__dfp_get_round() == 0);
  for(int mode = 0; mode <= 4; ++mode)
  {
    __dfp_set_round(mode);
    assert(__dfp_get_round() == mode);
  }
  return 0;
}
