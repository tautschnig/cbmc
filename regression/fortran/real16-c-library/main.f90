! On x86_64, C's long double is x87 extended precision, so no function
! of the C library computes the square root of a REAL(16), IEEE binary128
program quad
  implicit none
  real(16) :: q
  q = sqrt(2.0_16)
end program quad
