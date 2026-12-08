! An INTEGER zero raised to a negative power has no value (F2023
! 10.1.5.2.1, 10.1.5.2.4), also in a constant expression
program constant_zero_power
  implicit none
  integer, parameter :: k = 0 ** (-1)
  print *, k
end program constant_zero_power
