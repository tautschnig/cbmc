int default_handler(int x)
{
  return -x;
}

int handler(int) __attribute__((weak, alias("default_handler")));
