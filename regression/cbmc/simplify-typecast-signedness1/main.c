int nondet_int(void);

int main(void)
{
  int x = nondet_int();
  __CPROVER_assert((int)(unsigned)x == x, "round trip");
  __CPROVER_assert(
    (unsigned)x * 4u - (unsigned)(int)(unsigned)x * 4u == 0, "difference");
  // as in p - __CPROVER_POINTER_OFFSET(p) for p = &a[x]
  __CPROVER_assert(
    (__CPROVER_size_t)x * 4u -
        (__CPROVER_size_t)(int)(__CPROVER_size_t)x * 4u ==
      0,
    "difference size_t");
  return 0;
}
