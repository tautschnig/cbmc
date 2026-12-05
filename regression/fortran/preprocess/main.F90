! The upper-case suffix makes CBMC run the C preprocessor in
! traditional mode, as gfortran does: `//` stays an operator.
#define GREETING 'hello, ' // 'world'
program main
#include "decls.fi"
#ifdef DOUBLE
  real(8) :: x
#else
  real :: x
#endif
  s = GREETING
  x = (1.0
end program main
