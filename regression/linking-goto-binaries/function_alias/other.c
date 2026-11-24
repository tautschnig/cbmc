int target_function(int x)
{
  return x + 1;
}

int target_object = 42;

#ifdef __GNUC__
int alias_function(int) __attribute__((alias("target_function")));
extern int alias_object __attribute__((alias("target_object")));
#else
int alias_function(int x)
{
  return target_function(x);
}
int alias_object = 42;
#endif
