#ifndef COMMON_H
#define COMMON_H

// base.c is linked first and defines struct X without member b; the other
// files define it with b. Linking renames struct X of each of them and the
// structs Y1 to Y6 that refer to it. The renamed types are the same in all of
// these files, but they differ in which of the structs Z1 to Z3 they
// complete.
struct Z1;
struct Z2;
struct Z3;

struct X
{
  int a;
#ifdef SECOND_X
  int b;
#endif
};

struct Y1
{
  struct X *x;
  struct Z1 *z1;
  struct Z2 *z2;
  struct Z3 *z3;
};
struct Y2
{
  struct Y1 *y;
};
struct Y3
{
  struct Y2 *y;
};
struct Y4
{
  struct Y3 *y;
};
struct Y5
{
  struct Y4 *y;
};
struct Y6
{
  struct Y5 *y;
};

#endif
