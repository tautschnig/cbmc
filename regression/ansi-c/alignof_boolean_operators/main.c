// The result of a relational, equality or logical operator has type int in C
// (C11 6.5.3.3p5, 6.5.8p6, 6.5.9p3, 6.5.13p3, 6.5.14p3) and type bool in C++
// ([expr.unary.op], [expr.rel], [expr.eq], [expr.log.and], [expr.log.or]).
// sizeof and alignof must use that type.
#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)
#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

#ifdef __cplusplus
typedef bool result_type;
#else
typedef int result_type;
#endif

int x;
double d;

STATIC_ASSERT(sizeof(x > 0) == sizeof(result_type));
STATIC_ASSERT(sizeof(x == d) == sizeof(result_type));
STATIC_ASSERT(sizeof((x && x)) == sizeof(result_type));
STATIC_ASSERT(sizeof(x || d) == sizeof(result_type));
STATIC_ASSERT(sizeof(!x) == sizeof(result_type));

#ifdef __GNUC__
STATIC_ASSERT(__alignof__(x > 0) == __alignof__(result_type));
STATIC_ASSERT(__alignof__(x != d) == __alignof__(result_type));
STATIC_ASSERT(__alignof__((x && x)) == __alignof__(result_type));
STATIC_ASSERT(__alignof__(x || d) == __alignof__(result_type));
STATIC_ASSERT(__alignof__(!x) == __alignof__(result_type));

// alignment of other expressions
int a[2];
struct S
{
  char c;
  int i;
} s;
STATIC_ASSERT(__alignof__(x) == __alignof__(int));
STATIC_ASSERT(__alignof__(a[1]) == __alignof__(int));
STATIC_ASSERT(__alignof__(s) == __alignof__(int));
STATIC_ASSERT(__alignof__(s.c) == 1);
STATIC_ASSERT(__alignof__(x + 1) == __alignof__(int));
#endif

int main(void)
{
  return 0;
}
