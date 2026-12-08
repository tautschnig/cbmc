! F2023 10.1.12 allows a reference to an elemental standard intrinsic
! function in a constant expression, but CBMC computes SQRT with the C
! library at execution time only
program constant_c_library
  implicit none
  real, parameter :: root = sqrt(2.0)
  print *, root
end program constant_c_library
