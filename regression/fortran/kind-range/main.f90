! A kind type parameter that no type has, and that size_t cannot hold
program kind_range
  implicit none
  integer(kind=huge(0_16)) :: i
  print *, i
end program kind_range
