int main(int argc, char *argv[])
{
  (void)argv;
  char buf[2] = "a";
  char *p = buf;
  const char *cp = buf;
  // the result has type const char *
  *(argc > 1 ? p : cp) = 0;
  return 0;
}
