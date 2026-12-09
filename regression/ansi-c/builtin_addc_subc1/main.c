#define HAS_TYPE(e, T) _Generic((e), T: 1, default: 0)

unsigned c;
unsigned long cl;
unsigned long long cll;

_Static_assert(HAS_TYPE(__builtin_addc(0, 0, 0, &c), unsigned), "addc");
_Static_assert(HAS_TYPE(__builtin_addcl(0, 0, 0, &cl), unsigned long), "addcl");
_Static_assert(
  HAS_TYPE(__builtin_addcll(0, 0, 0, &cll), unsigned long long),
  "addcll");
_Static_assert(HAS_TYPE(__builtin_subc(0, 0, 0, &c), unsigned), "subc");
_Static_assert(HAS_TYPE(__builtin_subcl(0, 0, 0, &cl), unsigned long), "subcl");
_Static_assert(
  HAS_TYPE(__builtin_subcll(0, 0, 0, &cll), unsigned long long),
  "subcll");

#ifdef __clang__
unsigned char cb;
unsigned short cs;

_Static_assert(HAS_TYPE(__builtin_addcb(0, 0, 0, &cb), unsigned char), "addcb");
_Static_assert(
  HAS_TYPE(__builtin_addcs(0, 0, 0, &cs), unsigned short),
  "addcs");
_Static_assert(HAS_TYPE(__builtin_subcb(0, 0, 0, &cb), unsigned char), "subcb");
_Static_assert(
  HAS_TYPE(__builtin_subcs(0, 0, 0, &cs), unsigned short),
  "subcs");
#endif

// AWS-LC's crypto/internal.h selects the built-in with _Generic
#define GENERIC_ADDC(x, y, carry, out_carry)                                   \
  (_Generic(                                                                   \
    (x),                                                                       \
    unsigned: __builtin_addc,                                                  \
    unsigned long: __builtin_addcl,                                            \
    unsigned long long: __builtin_addcll))((x), (y), (carry), (out_carry))

unsigned long addc(unsigned long x, unsigned long y, unsigned long *carry)
{
  return GENERIC_ADDC(x, y, *carry, carry);
}

int main(void)
{
  return 0;
}
