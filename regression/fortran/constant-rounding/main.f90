! Constant expressions and the conversions of constants in PARAMETER,
! initializations, DATA and complex literals round to nearest, the
! initial rounding mode (F2023 17.4); a conversion to INTEGER truncates
! (16.9.110). 16777219 = 2**24 + 3 lies halfway between two REAL values
! and rounds to the even one, 16777220.
program constant_rounding
  implicit none
  real, parameter :: third = 1.0 / 3.0
  real, parameter :: narrowed = 1.0d0 / 3.0d0
  real, parameter :: big = 16777219
  double precision, parameter :: ratio = 2.0d0 / 3
  integer, parameter :: truncated = int(-2.7)
  complex, parameter :: z = (1, 16777219)
  real :: initialized = 16777219
  real :: d
  data d /16777219/
  if (third /= 0.333333343 .or. narrowed /= third) call fail(1)
  if (big /= 16777220.0 .or. initialized /= 16777220.0) call fail(2)
  if (d /= 16777220.0 .or. aimag(z) /= 16777220.0) call fail(3)
  if (ratio /= 0.66666666666666663d0) call fail(4)
  if (truncated /= -2) call fail(5)
end program constant_rounding
