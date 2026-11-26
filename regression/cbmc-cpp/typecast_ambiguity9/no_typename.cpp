// C++20 [temp.res]/2: tbase<T>::type depends on T and is not preceded by
// `typename', so it is taken not to denote a type, and `(tbase<T>::type) - y'
// is a difference. As tbase<int>::type does denote a type, the program is
// ill-formed.
// clang-format formats `(x) - y' as if it were a cast
// clang-format off
template <class T>
struct tbase
{
  typedef signed char type;
};

template <class T>
struct tderived : tbase<T>
{
  int f(int y) { return (tbase<T>::type) - y; }
};

int main()
{
  tderived<int> o;
  return o.f(200);
}
// clang-format on
