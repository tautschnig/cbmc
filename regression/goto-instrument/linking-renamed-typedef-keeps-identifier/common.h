#ifndef COMMON_H
#define COMMON_H

// base.c is linked first and defines struct X without member b; the other
// files define it with b, so that linking renames struct X and struct Y of
// each of them, and struct V, which refers to struct Y. base.c does not have
// the typedef V_t: it keeps its identifier.
struct X
{
  int a;
#ifdef SECOND_X
  int b;
#endif
};

struct Y
{
  struct X *x;
};

#ifdef SECOND_X
typedef struct V
{
  struct Y *y;
} V_t;
#endif

#endif
