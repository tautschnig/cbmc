! REAL(10) is gfortran's x87 extended precision on x86, one of the
! processor's approximation methods (F2023 7.4.3.2): its arithmetic
! rounds to a 64-bit significand, and SQRT computes with sqrtl, whose C
! type long double has the same representation
program extended
  implicit none
  real(10) :: x, y
  complex(10) :: z
  x = 1.0_10
  ! 1 + 2**(-63) has a 64-bit significand, which REAL(8) does not have
  y = x + 2.0_10**(-63)
  if (y == x) call fail(1)
  ! 1 + 2**(-64) lies halfway between 1 and 1 + 2**(-63): to even, 1
  if (x + 2.0_10**(-64) /= x) call fail(2)
  if (sqrt(4.0_10) /= 2.0_10) call fail(3)
  z = (1.0_10, 2.0_10)
  if (kind(z) /= 10 .or. aimag(z) /= 2.0_10) call fail(4)
  if (real(z, 8) /= 1.0d0) call fail(5)
end program extended
