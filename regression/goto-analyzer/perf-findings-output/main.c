#include <stddef.h>

size_t strlen(const char *s);

int count_x(const char *s)
{
  int n = 0;
  for(size_t i = 0; i < strlen(s); i++)
    if(s[i] == 'x')
      n++;
  return n;
}

int main(void)
{
  return 0;
}
