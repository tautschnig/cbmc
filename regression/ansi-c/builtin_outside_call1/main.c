// GCC permits naming a built-in function other than in a call. shim's
// include/system/stdlib.h and string.h declare the library functions with
// the types of the built-ins, for example
//   __typeof__(__builtin_abs) abs;
__typeof__(__builtin_abs) abs;
__typeof__(__builtin_labs) labs;
__typeof__(__builtin_ffsl) ffsl;
__typeof__(__builtin_strlen) strlen;
__typeof__(__builtin_popcountl) popcountl;

int (*abs_pointer)(int) = __builtin_abs;

_Static_assert(
  __builtin_types_compatible_p(__typeof__(abs), int(int)),
  "the type of abs");
_Static_assert(
  __builtin_types_compatible_p(__typeof__(ffsl), int(long)),
  "the type of ffsl");
_Static_assert(
  __builtin_types_compatible_p(__typeof__(popcountl), int(unsigned long)),
  "the type of popcountl");

int main(void)
{
  return abs(-1) + ffsl(1) + abs_pointer(1) - 3;
}
