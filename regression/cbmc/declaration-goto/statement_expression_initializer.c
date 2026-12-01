int f(int n)
{
  // r is in scope in its own initializer: the goto neither leaves nor
  // enters its scope.
  int r = ({
    if(n)
      goto out;
    1;
  });
  return r;
out:
  return -1;
}

int main(void)
{
  int n;
  __CPROVER_assert(f(n) == (n ? -1 : 1), "goto out of the initializer");
  return 0;
}
