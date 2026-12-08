! x ** n with an INTEGER exponent in a constant expression (F2023
! 10.1.12) evaluates during translation with the operations that the
! same expression performs at execution time: repeated squaring, and
! (1/x) ** -n for a REAL or COMPLEX x and a negative n. For INTEGER
! operands, x ** -n is the integer quotient 1/(x ** n) (10.1.5.2.1).
program constant_powers
  implicit none
  integer, parameter :: i1 = 2 ** 10
  integer, parameter :: i2 = (-2) ** 3
  integer, parameter :: i3 = 2 ** (-2)
  integer, parameter :: i4 = (-1) ** (-3)
  integer, parameter :: i5 = 1 ** (-5)
  integer(8), parameter :: i6 = 3_8 ** 39
  real, parameter :: r1 = 2.0 ** 3
  real, parameter :: r2 = 2.0 ** (-2)
  double precision, parameter :: r3 = 1.1d0 ** 7
  complex(8), parameter :: z1 = (1.0d0, 2.0d0) ** (-3)
  real :: a(2 ** 3)
  double precision :: x
  complex(8) :: z
  integer :: n
  if (i1 /= 1024 .or. i2 /= -8 .or. i3 /= 0) call fail(1)
  if (i4 /= -1 .or. i5 /= 1) call fail(2)
  if (i6 /= 4052555153018976267_8) call fail(3)
  if (r1 /= 8.0 .or. r2 /= 0.25) call fail(4)
  a(8) = r1
  ! the same values at execution time
  x = 1.1d0
  n = 7
  if (x ** n /= r3) call fail(6)
  z = (1.0d0, 2.0d0)
  n = -3
  if (z ** n /= z1) call fail(7)
end program constant_powers
