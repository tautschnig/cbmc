void c(int *);

// GCC and Clang ignore the cleanup attribute on anything but automatic local
// variables
__attribute__((cleanup(c))) int global;
__attribute__((cleanup(c))) void function(void);

void parameter(__attribute__((cleanup(c))) int p)
{
}

void f(void)
{
  static __attribute__((cleanup(c))) int static_local;
  extern __attribute__((cleanup(c))) int extern_local;
  typedef __attribute__((cleanup(c))) int type;
}
