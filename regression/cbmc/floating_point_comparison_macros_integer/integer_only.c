int main(int argc, char *argv[])
{
  (void)argv;
  // GCC: "non-floating-point arguments in call to function '__builtin_isless'"
  return __builtin_isless(argc, 1);
}
