int f(int x)
{
  // GCC and Clang report an undeclared identifier here, as it is not called
  // directly
  return _Generic(x, int: undeclared_function)(x);
}
