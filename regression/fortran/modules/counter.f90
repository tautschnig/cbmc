! A module with variables, a named constant, an initialized variable, a
! private entity and module procedures (F2023 14.2)
module counter
  implicit none
  integer, parameter :: limit = 10
  integer :: count = 0
  character(len=5) :: label = 'start'
  integer, private :: hidden = 3
  public :: bump, total
contains
  subroutine bump(by)
    integer, intent(in) :: by
    count = count + by + secret()
    if (count > limit) count = limit
  end subroutine bump
  integer function total()
    total = count
  end function total
  integer function secret()
    secret = hidden - 3
  end function secret
end module counter
