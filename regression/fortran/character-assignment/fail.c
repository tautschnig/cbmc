#include <stddef.h>

/* checks the characters that the Fortran program passes, with their
   length after the arguments, as gfortran passes it */
void bytes_(const char *text, const int *length, size_t text_length)
{
  __CPROVER_assert(text_length == (size_t)*length, "hidden length");
  static int call;
  ++call;
  if(call == 1)
    __CPROVER_assert(
      *length == 4 && text[0] == 'A' && text[1] == 'B' && text[2] == ' ' &&
        text[3] == ' ',
      "A is padded");
  else if(call == 2)
    __CPROVER_assert(text[0] == 'X' && text[1] == 'Y', "B is truncated");
  else if(call == 3)
    __CPROVER_assert(
      text[0] == 'A' && text[1] == 'B' && text[3] == ' ' && text[5] == ' ',
      "C is padded");
  else
    __CPROVER_assert(text[0] == 'Z', "D has its initial value");
}
