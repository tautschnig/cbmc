#define CONCAT(a, b) a##b
#define CONCAT2(a, b) CONCAT(a, b)

#define STATIC_ASSERT(condition)                                               \
  int CONCAT2(some_array, __LINE__)[(condition) ? 1 : -1]

#define IS_SIGNED(T) ((T)(-1) < (T)0)

#ifdef __GNUC__

// The sizes and signedness that GCC gives (Clang makes the enumerated types
// with a mode signed, also when no enumerator is negative).

// A mode in the enum specifier (after the enumerator list, or between "enum"
// and the tag) applies to the enumerated type: the mode gives the width, and
// the type is unsigned unless an enumerator is negative. Linux's vmlinux.h
// has enum rw_hint { ... } __attribute__((mode(byte))).
enum rw_hint
{
  WRITE_LIFE_NOT_SET = 0,
  WRITE_LIFE_EXTREME = 5
} __attribute__((mode(byte)));
STATIC_ASSERT(sizeof(enum rw_hint) == 1 && !IS_SIGNED(enum rw_hint));
struct inode
{
  char c;
  enum rw_hint i_write_hint;
};
STATIC_ASSERT(sizeof(struct inode) == 2);

enum b2
{
  b2a = -1
} __attribute__((mode(byte)));
STATIC_ASSERT(sizeof(enum b2) == 1 && IS_SIGNED(enum b2));
enum q1
{
  q1a,
  q1b = 200
} __attribute__((mode(QI)));
STATIC_ASSERT(sizeof(enum q1) == 1 && !IS_SIGNED(enum q1));
enum q2
{
  q2a = -128,
  q2b = 127
} __attribute__((__mode__(__QI__)));
STATIC_ASSERT(sizeof(enum q2) == 1 && IS_SIGNED(enum q2));
enum h1
{
  h1a
} __attribute__((mode(HI)));
STATIC_ASSERT(sizeof(enum h1) == 2 && !IS_SIGNED(enum h1));
enum h2
{
  h2a = -1
} __attribute__((mode(HI)));
STATIC_ASSERT(sizeof(enum h2) == 2 && IS_SIGNED(enum h2));
enum s1
{
  s1a
} __attribute__((mode(SI)));
STATIC_ASSERT(sizeof(enum s1) == 4 && !IS_SIGNED(enum s1));
enum d1
{
  d1a
} __attribute__((mode(DI)));
STATIC_ASSERT(sizeof(enum d1) == 8 && !IS_SIGNED(enum d1));
enum d2
{
  d2a = -1
} __attribute__((mode(DI)));
STATIC_ASSERT(sizeof(enum d2) == 8 && IS_SIGNED(enum d2));
enum w1
{
  w1a
} __attribute__((mode(word)));
STATIC_ASSERT(sizeof(enum w1) == sizeof(long) && !IS_SIGNED(enum w1));
enum p2
{
  p2a = -1
} __attribute__((mode(pointer)));
STATIC_ASSERT(sizeof(enum p2) == sizeof(void *) && IS_SIGNED(enum p2));
enum __attribute__((mode(byte))) k1
{
  k1a,
  k1b
};
STATIC_ASSERT(sizeof(enum k1) == 1 && !IS_SIGNED(enum k1));
enum __attribute__((mode(HI))) k2
{
  k2a = -5
};
STATIC_ASSERT(sizeof(enum k2) == 2 && IS_SIGNED(enum k2));

// Objects declared together with the enumerated type have that type.
enum d3
{
  d3a,
  d3b
} __attribute__((mode(byte))) d3v,
  *d3p;
typedef enum d3 d3_t;
STATIC_ASSERT(sizeof(d3v) == 1 && sizeof(*d3p) == 1);
STATIC_ASSERT(_Generic(d3v, d3_t: 1, default: 0));
STATIC_ASSERT(_Generic(d3p, d3_t *: 1, default: 0));

// In any other position, the mode applies to the declared object or typedef
// only, which gets an integer type with the signedness of the enumerated
// type; the enumerated type does not change.
__attribute__((mode(byte))) enum o1 { o1a, o1b } o1v;
STATIC_ASSERT(sizeof(o1v) == 1 && sizeof(enum o1) == 4);

typedef enum t2
{
  t2a,
  t2b
} t2_t __attribute__((mode(QI)));
STATIC_ASSERT(sizeof(t2_t) == 1 && !IS_SIGNED(t2_t));
STATIC_ASSERT(sizeof(enum t2) == 4);

typedef enum t3
{
  t3a = -3
} t3_t __attribute__((mode(HI)));
STATIC_ASSERT(sizeof(t3_t) == 2 && IS_SIGNED(t3_t));
STATIC_ASSERT(sizeof(enum t3) == 4);

enum o2
{
  o2a,
  o2b
};
enum o2 o2v __attribute__((mode(QI)));
enum o2 __attribute__((mode(HI))) o2w;
STATIC_ASSERT(sizeof(o2v) == 1 && sizeof(o2w) == 2 && sizeof(enum o2) == 4);
STATIC_ASSERT(!IS_SIGNED(__typeof__(o2v)));

enum o3
{
  o3a = -1,
  o3b
};
enum o3 o3v __attribute__((mode(HI)));
STATIC_ASSERT(sizeof(o3v) == 2 && sizeof(enum o3) == 4);
STATIC_ASSERT(IS_SIGNED(__typeof__(o3v)));

STATIC_ASSERT(sizeof(enum k2 __attribute__((mode(QI)))) == 1);
STATIC_ASSERT(sizeof(enum k2) == 2);

#endif

int main(void)
{
  return 0;
}
