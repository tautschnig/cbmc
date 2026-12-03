// a variadic function without named parameters (C23)
typedef int (*hook_fn_t)(...);

int hook(...)
{
  return 42;
}

hook_fn_t hook_pointer = hook;

int main(void)
{
  __CPROVER_assert(hook(1, "two") == 42, "call with arguments");
  __CPROVER_assert(hook() == 42, "call without arguments");
  __CPROVER_assert(hook_pointer == hook, "pointer to the function");
  return 0;
}
