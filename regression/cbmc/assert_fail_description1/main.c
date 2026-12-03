void __assert_fail(const char *, const char *, unsigned int, const char *);

// as NetworkManager's nm_assert does
#define MORE_ASSERTS 0
#define my_assert(cond)                                                        \
  ((cond) ? (void)0                                                            \
          : __assert_fail(                                                     \
              MORE_ASSERTS ? "" #cond "" : "<dropped>",                        \
              __FILE__,                                                        \
              __LINE__,                                                        \
              "main"))

int main(void)
{
  int x;
  my_assert(x > 0);

  // the message may also be known only at run time
  const char *message = x > 10 ? "large" : "small";
  if(x == 5)
    __assert_fail(message, __FILE__, __LINE__, "main");

  __CPROVER_assert(x != 3, 1 ? "selected" : "not selected");
  return 0;
}
