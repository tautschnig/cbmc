int main(void)
{
  // before C23, auto is a storage-class specifier, and the type is int
  auto d = 1.5;
  _Static_assert(_Generic(d, int: 1, default: 0), "implicit int");
  return d;
}
