extern unsigned long long __CPROVER_cost_unknown_calls;

void external(void);
int nondet_int(void);

void defined(void)
{
}

int main()
{
  // input generators and functions with a body have known cost
  int x = nondet_int();
  defined();
  __CPROVER_assert(__CPROVER_cost_unknown_calls == 0, "known cost");

  // a function without a body has unknown cost, also via a function pointer
  void (*fp)(void) = x ? external : defined;
  external();
  fp();
  __CPROVER_assert(__CPROVER_cost_unknown_calls >= 1, "unknown cost");
  __CPROVER_assert(
    __CPROVER_cost_unknown_calls == (x ? 2 : 1), "unknown calls counted");

  return 0;
}
