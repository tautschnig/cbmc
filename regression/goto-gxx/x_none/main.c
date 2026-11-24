// After -x none, g++ compiles a file named *.c as C++ again: linkage
// specifications and references are C++ only.
extern "C" int f(int);

int g(int &x)
{
  return f(x);
}
