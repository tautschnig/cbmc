_Bool nondet_bool(void);

int main()
{
  int x1 = 0, x2 = 0, x3 = 0, x4 = 0, x5 = 0, x6 = 0, x7 = 0, x8 = 0;
  unsigned n;
  for(unsigned i = 0; i < n; ++i)
  {
    // (each variable's candidates fail independently of the others')
    if(nondet_bool())
      x1 = 1;
    if(nondet_bool())
      x2 = 1;
    if(nondet_bool())
      x3 = 1;
    if(nondet_bool())
      x4 = 1;
    if(nondet_bool())
      x5 = 1;
    if(nondet_bool())
      x6 = 1;
    if(nondet_bool())
      x7 = 1;
    if(nondet_bool())
      x8 = 1;
  }
  __CPROVER_assert(x1 + x2 + x3 + x4 + x5 + x6 + x7 + x8 <= 8, "at most 8");
  return 0;
}
