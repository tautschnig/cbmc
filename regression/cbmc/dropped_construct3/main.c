#include <stddef.h>

struct with_complex
{
  char c;
  _Complex double z;
};

struct with_alignas
{
  char c;
  _Alignas(double) char k;
};

struct plain
{
  char c;
  int i;
};

typedef int aliasing_int __attribute__((may_alias));

#pragma STDC FENV_ROUND FE_TOWARDZERO

int main()
{
  aliasing_int a = 0;
  return (int)offsetof(struct with_complex, z) +
         (int)offsetof(struct with_alignas, k) + (int)sizeof(struct plain) + a;
}
