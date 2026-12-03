int nondet_int(void);

static int f(int x)
{
  return x;
}

int main()
{
  int a[2];
  int *p = a;
  unsigned long n = nondet_int() ? 1 : 2;

  // __CPROVER_r_ok has a pointer operand and an operand with a value set
  _Bool readable = __CPROVER_r_ok(p, n);

  // Calling f through a pointer of another type passes the argument as
  // byte_extract(p, 0) of type int: a pointer and an offset with a value set
  int (*fp)(int *) = (int (*)(int *))f;
  int r = fp(p);

  __CPROVER_assert(n != 3, "n is 1 or 2");
  __CPROVER_assert(readable, "p is readable");

  return r;
}
