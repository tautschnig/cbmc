// An asm label on a later declaration applies to the function or object
// also before that declaration (GCC; Clang rejects it after the first use).
extern int x;
int get_x(void)
{
  return x;
}
int *px = &x;
int x __asm__("y") = 1;

int f(void);
int call_f(void)
{
  return f();
}
int f(void) __asm__("g");
int f(void)
{
  return 2;
}

static int s;
int get_s(void)
{
  return s;
}
static int s __asm__("t") = 3;

int main(void)
{
  __CPROVER_assert(get_x() == 1, "use of x before the label");
  __CPROVER_assert(px == &x && *px == 1, "address of x before the label");
  __CPROVER_assert(call_f() == 2, "call of f before the label");
  __CPROVER_assert(get_s() == 3, "use of s before the label");
  return 0;
}
