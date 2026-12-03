int main(void)
{
  int x;
  const char *message = "message";
  __CPROVER_assert(x != 3, message);
  return 0;
}
