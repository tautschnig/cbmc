extern unsigned long long __CPROVER_cost_steps;

int g(int x)
{
  return x + 1;
}

int f(int n)
{
  int s = 0;
  for(int i = 0; i < n; ++i)
    s = g(s);
  return s;
}

int main()
{
  // one step for entering main
  __CPROVER_assert(__CPROVER_cost_steps == 1, "main entry");

  // f: one entry, three taken back-edges, three calls of g
  f(3);
  __CPROVER_assert(__CPROVER_cost_steps == 8, "f(3)");

  // do-while: the back-edge is taken twice for three iterations
  int i = 0;
  do
    ++i;
  while(i < 3);
  __CPROVER_assert(__CPROVER_cost_steps == 10, "do-while");

  // a loop that is not entered costs nothing
  for(int j = 0; j < 0; ++j)
    ;
  __CPROVER_assert(__CPROVER_cost_steps == 10, "empty loop");

  // a goto loop
  int k = 0;
again:
  ++k;
  if(k < 4)
    goto again;
  __CPROVER_assert(__CPROVER_cost_steps == 13, "goto loop");

  return 0;
}
