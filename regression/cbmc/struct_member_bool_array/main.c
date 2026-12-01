struct S
{
  __CPROVER_bool flags[3];
  int x;
};

struct S nondet_S(void);

int main(void)
{
  struct S s = nondet_S();
  struct S t = s;
  t.flags[1] = !s.flags[1];
  __CPROVER_assert(t.flags[1] != s.flags[1], "updated element");
  __CPROVER_assert(
    t.flags[0] == s.flags[0] && t.flags[2] == s.flags[2],
    "other elements unchanged");
  __CPROVER_assert(t.flags[0], "nondeterministic element");
  return 0;
}
