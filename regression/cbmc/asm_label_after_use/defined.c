// Clang ignores an asm label on a declaration after the definition, and so
// does GCC (with a warning) unless it has already processed certain other
// asm labels in the file.
int z = 4;
int get_z(void)
{
  return z;
}
extern int z __asm__("w");
int get_z_after(void)
{
  return z;
}

int f(void)
{
  return 5;
}
int f(void) __asm__("g");

int main(void)
{
  __CPROVER_assert(get_z() == 4, "use of z before the label");
  __CPROVER_assert(get_z_after() == 4, "use of z after the label");
  __CPROVER_assert(f() == 5, "call of f after the label");
  return 0;
}
