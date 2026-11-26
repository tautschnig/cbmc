int fixed(int n)
{
  __builtin_va_list ap;
  // GCC and Clang reject va_start in a function without variable arguments
  __builtin_c23_va_start(ap);
  __builtin_va_end(ap);
  return n;
}

int main(void)
{
  return fixed(0);
}
