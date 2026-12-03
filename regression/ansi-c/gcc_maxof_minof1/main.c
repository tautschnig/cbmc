#include <limits.h>
#include <stdint.h>

// GCC 16's _Maxof and _Minof give the largest and the smallest value of an
// integer type, as integer constant expressions of that type. shadow uses
// them when __GNUC__ >= 16.
typedef unsigned int gid_type;

enum e
{
  A = -1,
  B = 5
};
typedef enum e enum_e;

_Static_assert(_Maxof(int) == INT_MAX, "int");
_Static_assert(_Minof(int) == INT_MIN, "int");
_Static_assert(_Maxof(unsigned long) == ULONG_MAX, "unsigned long");
_Static_assert(_Minof(unsigned long) == 0, "unsigned long");
_Static_assert(_Maxof(long long) == LLONG_MAX, "long long");
_Static_assert(_Minof(long long) == LLONG_MIN, "long long");
_Static_assert(_Maxof(signed char) == SCHAR_MAX, "signed char");
_Static_assert(_Minof(signed char) == SCHAR_MIN, "signed char");
_Static_assert(_Maxof(char) == CHAR_MAX, "char");
_Static_assert(_Minof(char) == CHAR_MIN, "char");
_Static_assert(_Maxof(_Bool) == 1, "_Bool");
_Static_assert(_Minof(_Bool) == 0, "_Bool");
_Static_assert(_Maxof(gid_type) == UINT_MAX, "typedef");
_Static_assert(_Maxof(int64_t) == INT64_MAX, "int64_t");
_Static_assert(_Maxof(const volatile short) == SHRT_MAX, "qualified");
// an enumerated type has the range of its compatible integer type
_Static_assert(_Maxof(enum e) == INT_MAX, "enum");
_Static_assert(_Minof(enum e) == INT_MIN, "enum");

// the result has the (unqualified) type of the operand
_Static_assert(sizeof(_Maxof(short)) == sizeof(short), "short");
_Static_assert(_Generic(_Maxof(short), short: 1, default: 0), "short");
_Static_assert(
  _Generic(_Minof(unsigned char), unsigned char: 1, default: 0),
  "unsigned char");
_Static_assert(_Generic(_Maxof(const long), long: 1, default: 0), "long");
_Static_assert(_Generic(_Maxof(enum e), enum_e: 1, default: 0), "enum");

int get_id(unsigned long value, gid_type *id)
{
  // as in shadow's a2i macro
  gid_type min = _Minof(gid_type);
  gid_type max = _Maxof(gid_type);
  if(value < min || value > max)
    return -1;
  *id = value;
  return 0;
}

int main(void)
{
  gid_type id;
  return get_id(42, &id);
}
