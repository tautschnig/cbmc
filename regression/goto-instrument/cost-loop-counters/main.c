extern unsigned long long __CPROVER_cost_loop_main_0;
extern unsigned long long __CPROVER_cost_loop_main_1;
extern unsigned long long __CPROVER_cost_loop_main_2;
extern unsigned long long __CPROVER_cost_steps;

int main()
{
  for(int i = 0; i < 3; ++i)
    for(int j = 0; j < i; ++j)
      ;
  for(int k = 0; k < 5; ++k)
    ;
  // loop 0 is the inner loop of the nest, loop 1 the outer one
  __CPROVER_assert(__CPROVER_cost_loop_main_0 == 3, "inner loop");
  __CPROVER_assert(__CPROVER_cost_loop_main_1 == 3, "outer loop");
  __CPROVER_assert(__CPROVER_cost_loop_main_2 == 5, "second loop");
  __CPROVER_assert(__CPROVER_cost_steps == 1 + 3 + 3 + 5, "steps");
  return 0;
}
