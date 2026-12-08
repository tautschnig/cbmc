! Complex arithmetic, negation and conversions in constant expressions
! (F2023 10.1.12) evaluate during translation, with the operations on
! the parts that the same expressions perform at execution time, and
! round to nearest (17.4).
program complex_constants
  implicit none
  complex, parameter :: sum = (1.0, 2.0) + (3.0, -1.0)
  complex, parameter :: difference = (1.0, 2.0) - 1
  complex, parameter :: product = (1.0, 2.0) * 2
  complex, parameter :: quotient = (1.0, 2.0) / (3.0, 4.0)
  complex, parameter :: negated = -(1.0, 2.0)
  complex, parameter :: converted = cmplx(1.0, 2.0) * 2
  complex, parameter :: square = (1.0, 2.0) ** 2
  real, parameter :: real_part = real((1.0, 2.0) * 3)
  real, parameter :: imaginary_part = aimag((1.0, 2.0) * (0.0, 1.0))
  complex, parameter :: narrowed = (1.0d0, 16777217.0d0) * 1
  complex(8), parameter :: widened = (1.0, 2.0)
  complex :: a, b
  if (sum /= (4.0, 1.0) .or. difference /= (0.0, 2.0)) call fail(1)
  if (product /= (2.0, 4.0) .or. converted /= product) call fail(2)
  if (real(quotient) /= 0.44 .or. aimag(quotient) /= 0.08) call fail(3)
  if (negated /= (-1.0, -2.0) .or. square /= (-3.0, 4.0)) call fail(4)
  if (real_part /= 3.0 .or. imaginary_part /= 1.0) call fail(5)
  if (aimag(narrowed) /= 16777216.0) call fail(6)
  if (widened /= (1.0d0, 2.0d0)) call fail(7)
  ! the same values at execution time
  a = (1.0, 2.0)
  b = (3.0, 4.0)
  if (a / b /= quotient .or. a ** 2 /= square) call fail(8)
end program complex_constants
