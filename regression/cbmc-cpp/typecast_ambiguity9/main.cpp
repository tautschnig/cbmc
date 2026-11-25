// C++20 [temp.res]/2: a name that depends on a template parameter does not
// denote a type unless preceded by `typename', so `(T::value) - y' is a
// difference, and `(typename T::type) - y' is a cast of -y. The type checker
// does not support names qualified by a template parameter, hence the tests
// check the parse tree.
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
template <class T>
int f(int y)
{
#ifdef TYPENAME
  return (typename T::type) - y;
#else
  return (T::value) - y;
#endif
}
// clang-format on
