// glibc's __THROW expands to "noexcept (true)" in C++11 and later
extern "C" int remove(const char *) noexcept(true);
void g() noexcept;

constexpr int c = 1;
static_assert(c == 1, "constexpr variable");

decltype(nullptr) p = nullptr;

int main()
{
  return 0;
}
