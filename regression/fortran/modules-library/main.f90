! A module and a program that calls an intrinsic which the C library
! implements, so that CBMC links that library after type checking
module m
  implicit none
  real :: x = 0.5
end module m

program main
  use m
  implicit none
  if (abs(sin(x)) > 1.0) call fail(1)
end program main
