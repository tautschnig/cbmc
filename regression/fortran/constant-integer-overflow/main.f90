! An INTEGER operation whose value its kind cannot represent has no
! value in this processor's arithmetic (F2023 10.1.5.2.4); in a constant
! expression, it is an error, not a value that wraps around
program constant_integer_overflow
  implicit none
  integer, parameter :: k = huge(0) + 1
  print *, k
end program constant_integer_overflow
