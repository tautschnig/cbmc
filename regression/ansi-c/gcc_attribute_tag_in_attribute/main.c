#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)

#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

struct X
{
  long l;
};
union U
{
  long l;
  char c;
};
enum E
{
  E1
};

// A tag in an attribute between "struct", "union" or "enum" and the tag of
// the declaration: both are looked up as tags.
struct __attribute__((aligned(sizeof(struct X)))) S1
{
  char c;
};
STATIC_ASSERT(__alignof__(struct S1) == sizeof(struct X));
struct S1 s1;

union __attribute__((aligned(sizeof(union U)))) V
{
  char c;
};
STATIC_ASSERT(__alignof__(union V) == sizeof(union U));

struct __attribute__((aligned(sizeof(enum E)))) S2
{
  char c;
};
STATIC_ASSERT(__alignof__(struct S2) == sizeof(enum E));

// Y is a typedef name and a tag.
typedef char Y;
struct Y
{
  long l;
};
struct __attribute__((aligned(sizeof(struct Y)))) S3
{
  Y y;
};
STATIC_ASSERT(__alignof__(struct S3) == sizeof(struct Y));
STATIC_ASSERT(sizeof(Y) == 1);

// A tag in an attribute after the body, with and without a declarator: the
// declarator is not a tag.
struct S4
{
  char c;
} __attribute__((aligned(sizeof(struct X)))) s4;
STATIC_ASSERT(__alignof__(struct S4) == sizeof(struct X));
STATIC_ASSERT(sizeof(s4) == sizeof(struct X));

struct S5
{
  char c;
} __attribute__((aligned(sizeof(struct X))));
STATIC_ASSERT(__alignof__(struct S5) == sizeof(struct X));

// A tag in an attribute of a declarator.
char c6 __attribute__((aligned(sizeof(struct X))));

// A tag in an attribute does not take the tag lookup of the declaration.
enum __attribute__((aligned(sizeof(struct X)), mode(byte))) F
{
  F1
};
STATIC_ASSERT(sizeof(enum F) == 1);
enum F f = F1;

int main(void)
{
  return s1.c + s4.c + c6 + f;
}
