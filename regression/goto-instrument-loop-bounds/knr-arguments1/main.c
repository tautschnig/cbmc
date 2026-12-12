// Calls to a function without a prototype in a loop: the arguments' types
// differ from the parameters' in the definition (undefined behaviour, which
// compilers accept), as in canna's catdic, whose Message has int
// parameters for its format's arguments. The loop bound analysis inlines
// the loop-free callee.
void message();

int last;

void f(int n)
{
  char line[10];
  for(int i = 0; i < n; i++)
  {
    // a pointer for the int parameter a
    message("%s", line);
    // a double for the int parameter a
    message("%f", 1.5);
  }
}

void message(fmt, a) char *fmt;
int a;
{
  last = a;
}

int main()
{
  return 0;
}
