#include <stdint.h>
int x, y;
intptr_t s = (intptr_t)&x + (intptr_t)&y;
int main(void)
{
  return s != 0;
}
