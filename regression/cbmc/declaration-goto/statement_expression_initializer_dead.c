int main(void)
{
  int n = 1;
  int *p = 0;
  {
    // r is in scope in its own initializer: the goto leaves its scope.
    int r = ({
      p = &r;
      if(n)
        goto out;
      1;
    });
  }
out:
  *p = 1;
  return 0;
}
