extern unsigned long long __CPROVER_cost_steps;

void g(void)
{
}

int main()
{
  for(int i = 0; i < 3; ++i)
    g();
  __CPROVER_assert(__CPROVER_cost_steps == 3, "steps");
  return 0;
}
