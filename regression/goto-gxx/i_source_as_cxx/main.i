// g++ compiles a file named *.i as preprocessed C++: linkage specifications
// and references are C++ only.
extern "C" int f(int);

int g(int &x)
{
  return f(x);
}
