#include <assert.h>

enum f : unsigned char
{
  F0,
  F1
};

int main(int argc, char *argv[])
{
  (void)argv;
  int c = argc > 1;
  unsigned char ua = 1, ub = 2;
  enum f fx = F0, fy = F1;
  _Bool b1 = 0, b2 = 1;

  // C11 6.5.15p5: the operands undergo the integer promotions, so the result
  // has type int
  assert(sizeof(c ? ua : ub) == sizeof(int));
  __typeof__(c ? ua : ub) t = 300;
  assert(t == 300);
  __typeof__(c ? fx : fy) tf = 300;
  assert(tf == 300);
  __typeof__(c ? b1 : b2) tb = 2;
  assert(tb == 2);

  // values are unchanged
  assert((c ? ua : ub) == (c ? 1 : 2));
  assert(-(c ? ua : ub) < 0);
  assert((c ? fx : fy) == (c ? F0 : F1));
  return 0;
}
