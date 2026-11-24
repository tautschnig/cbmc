// Preprocessed C++, given as such by -x c++-cpp-output despite the .i suffix:
// linkage specifications and references are C++ only.
extern "C" int f(int);

int g(int &x)
{
  return f(x);
}
