#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)

#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

// Identifiers in an attribute between "enum", "struct" or "union" and the tag
// are not tags, and the tag still follows.
enum __attribute__((mode(byte))) E
{
  A,
  B
};
STATIC_ASSERT(sizeof(enum E) == 1);
enum E e = B;

typedef long L;
struct __attribute__((aligned(sizeof(L)))) S
{
  char c;
};
STATIC_ASSERT(_Alignof(struct S) == sizeof(L));
struct S s;

int main(void)
{
  // The mode name is not looked up as an identifier.
  int QI = 0;
  typedef int T __attribute__((mode(QI)));
  STATIC_ASSERT(sizeof(T) == 1);
  return QI;
}
