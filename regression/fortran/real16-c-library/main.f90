! On x86_64, C's long double is x87 extended precision; REAL(16), IEEE
! binary128, uses the _Float128 functions of the C library, as gfortran
! calls sqrtf128
program quad
  implicit none
  real(16), parameter :: tiny = 2.0_16 ** (-100)
  real(16) :: x, q
  ! (1 + 2**-100)**2 rounded to binary128; x87 precision rounds x to 1
  x = 1 + 2 * tiny
  q = sqrt(x)
  if (x == 1) call fail(1)
  if (q /= 1 + tiny) call fail(2)
end program quad
