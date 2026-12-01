#include <assert.h>

int main(void)
{
  unsigned x;
  if(x >= 3 && x < 10)
  {
    // x - 5 wraps around for x < 5
    unsigned y = x - 5;
    assert(y <= 5);
    // x - 20 wraps around for every x
    unsigned z = x - 20;
    assert(z >= 0xFFFFFFE0u);
  }

  int i;
  if(i >= -1 && i <= 5)
  {
    // (unsigned)-1 is UINT_MAX
    unsigned u = (unsigned)i;
    assert(u <= 5);
    // 299 to 306 wrap around to 43 to 50
    int j = i + 300;
    unsigned char c = (unsigned char)j;
    assert(c >= 43 && c <= 50);
  }

  return 0;
}
