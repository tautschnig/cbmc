#include <string.h>

// Arrays wider than 16384 bits use the array theory by default
// (--arrays-uf auto), while members of structs and unions keep their bits.
union U
{
  char a[2100];
  int x;
};

struct S
{
  int arr[520];
  int tag;
};

struct T
{
  struct S s;
  long pad;
};

unsigned nondet_unsigned(void);

int main(void)
{
  union U u;
  u.x = 0x01020304;
  unsigned i = nondet_unsigned();
  __CPROVER_assume(i < 4);
  char c = u.a[i];
  __CPROVER_assert(c >= 1 && c <= 4, "union bytes");
  __CPROVER_assert(c != 3, "union byte 3");

  struct T t;
  unsigned j = nondet_unsigned();
  __CPROVER_assume(j < 520);
  t.s.arr[j] = 42;
  int copy[520];
  memcpy(copy, t.s.arr, sizeof(copy));
  __CPROVER_assert(copy[j] == 42, "memcpy from member");
  struct T t2 = t;
  __CPROVER_assert(t2.s.arr[j] == 42, "struct copy");
  t.s.arr[j] = 41;
  __CPROVER_assert(t2.s.arr[j] == 42, "copy unchanged");
  __CPROVER_assert(t.s.arr[j] == 42, "updated");

  int m[24][24];
  unsigned a = nondet_unsigned(), b = nondet_unsigned();
  __CPROVER_assume(a < 24 && b < 24);
  m[a][b] = 7;
  int row[24];
  memcpy(row, m[a], sizeof(row));
  __CPROVER_assert(row[b] == 7, "nested row");
  struct S s3;
  memcpy(s3.arr, copy, sizeof(copy));
  __CPROVER_assert(s3.arr[j] == 42, "into member");
  __CPROVER_assert(s3.arr[j] != 42, "into member, negated");
  return 0;
}
