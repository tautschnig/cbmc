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
! the predefined macros are gfortran's, without __CPROVER__
#if defined(__GFORTRAN__) && !defined(__CPROVER__) && !defined(__flang__)
  x = 1.0
#else
  x = 2.0
#endif
end program main
