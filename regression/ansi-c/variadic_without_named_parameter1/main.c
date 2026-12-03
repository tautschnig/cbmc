// C23 permits variadic functions without named parameters; GCC accepts them
// in all C modes. sudo's sudo_plugin.h has, for C23,
//   typedef int (*sudo_hook_fn_t)(...);
typedef int (*sudo_hook_fn_t)(...);

int hook(...);

struct hooks
{
  sudo_hook_fn_t hook_fn;
  void (*callback)(...);
};

int call(sudo_hook_fn_t f)
{
  return f(1, "two", 3.0) + f();
}

int main(void)
{
  struct hooks h = {hook, 0};
  return h.hook_fn == hook ? 0 : call(hook);
}
