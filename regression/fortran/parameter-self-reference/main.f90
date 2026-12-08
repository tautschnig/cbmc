! A named constant is not one in its own value (F2023 8.5.13): dp has
! no value yet where the kind parameter refers to it
program recursive_parameter
  implicit none
  integer, parameter :: dp = kind(1.0_dp)
end program recursive_parameter
