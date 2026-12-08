! An object of a common block cannot be an automatic object (F2023
! C8123): the length of z is not a constant expression
subroutine sub
  common n, z
  integer :: n
  character(len=n) :: z
end subroutine sub
