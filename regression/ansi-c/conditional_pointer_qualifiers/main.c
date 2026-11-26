// C11 6.5.15p6: if both operands of the conditional operator are pointers, the
// result points to a type with all the type qualifiers of the types that the
// operands point to.
#define HAS_TYPE(e, T) __builtin_types_compatible_p(__typeof__(e), T)

int c;
char *p;
const char *cp;
volatile char *vcp;
const volatile char *cvcp;
void *vp;
const void *cvp;
int *ip;
volatile int vi;
char *restrict *rpp;
char **pp;
char buf[2];
const char cbuf[2];

// pointers to differently qualified versions of the same type
_Static_assert(HAS_TYPE(c ? p : cp, const char *), "");
_Static_assert(HAS_TYPE(c ? cp : p, const char *), "");
_Static_assert(HAS_TYPE(c ? vcp : cp, const volatile char *), "");
_Static_assert(HAS_TYPE(c ? ip : &vi, volatile int *), "");
_Static_assert(HAS_TYPE(c ? rpp : pp, char *restrict *), "");
_Static_assert(HAS_TYPE(c ? buf : cbuf, const char *), "");

// a pointer to (qualified) void and a pointer to an object type
_Static_assert(HAS_TYPE(c ? vp : cp, const void *), "");
_Static_assert(HAS_TYPE(c ? cvp : p, const void *), "");
_Static_assert(HAS_TYPE(c ? cvp : vcp, const volatile void *), "");

// a null pointer constant and a pointer: the type of the pointer
_Static_assert(HAS_TYPE(c ? (void *)0 : cp, const char *), "");
_Static_assert(HAS_TYPE(c ? 0 : cvcp, const volatile char *), "");
_Static_assert(HAS_TYPE(c ? p : 0, char *), "");

int main(void)
{
  return 0;
}
