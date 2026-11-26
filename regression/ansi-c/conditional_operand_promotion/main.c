// C11 6.5.15p5: if both operands of the conditional operator have arithmetic
// type, the result has the type that the usual arithmetic conversions yield.
// These include the integer promotions (C11 6.3.1.8p1), also when both
// operands have the same type.
#define HAS_TYPE(e, T) __builtin_types_compatible_p(__typeof__(e), T)

enum e
{
  A = 1,
  B = 2
};
enum n
{
  N0 = -1,
  N1
};
enum f : unsigned char
{
  F0,
  F1
};

struct bit_fields
{
  unsigned a : 3, b : 3;
  signed c : 3;
  _Bool d : 1;
} s;

int c;
_Bool b1, b2;
unsigned char ua, ub;
signed char sa, sb;
short ha, hb;
unsigned short uha, uhb;
enum e x, y;
enum n nx, ny;
enum f fx, fy;
int ia, ib;
unsigned int uia, uib;
long la, lb;
float fla, flb;
double da, db;

_Static_assert(HAS_TYPE(c ? b1 : b2, int), "");
_Static_assert(HAS_TYPE(c ? ua : ub, int), "");
_Static_assert(HAS_TYPE(c ? sa : sb, int), "");
_Static_assert(HAS_TYPE(c ? ha : hb, int), "");
_Static_assert(sizeof(c ? uha : uhb) == sizeof(int), "");
_Static_assert(HAS_TYPE(c ? s.a : s.b, int), "");
_Static_assert(HAS_TYPE(c ? s.c : s.c, int), "");
_Static_assert(HAS_TYPE(c ? s.d : s.d, int), "");
_Static_assert(_Generic(c ? ua : ub, int: 1, default: 0), "");
_Static_assert(sizeof(c ? ua : ub) == sizeof(int), "");

// enumerated types are promoted as their underlying types are
_Static_assert(HAS_TYPE(c ? x : y, unsigned int), "");
_Static_assert(HAS_TYPE(c ? nx : ny, int), "");
_Static_assert(HAS_TYPE(c ? fx : fy, int), "");
_Static_assert(HAS_TYPE(c ? F0 : F1, int), "");

// the GCC extension `c ? : b`
_Static_assert(HAS_TYPE(ua ?: ub, int), "");

// types that the conversions do not change
_Static_assert(HAS_TYPE(c ? ia : ib, int), "");
_Static_assert(HAS_TYPE(c ? uia : uib, unsigned int), "");
_Static_assert(HAS_TYPE(c ? la : lb, long), "");
_Static_assert(HAS_TYPE(c ? fla : flb, float), "");
_Static_assert(HAS_TYPE(c ? da : db, double), "");

int main(void)
{
  return 0;
}
