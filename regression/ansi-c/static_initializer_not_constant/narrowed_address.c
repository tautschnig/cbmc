#include <stdint.h>
int x;
char c = (char)(intptr_t)&x;
int main(void)
{
  return c;
}
