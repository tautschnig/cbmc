! Fortran 90 free source form (F2023 6.3.2)
module shapes
  implicit none
  private
  public :: area, sq
  interface area
    module procedure area_square
  end interface area
contains
  pure function area_square(side) result(a)
    real, intent(in) :: side
    real :: a
    a = side**2
  end function area_square
  integer function sq(n); integer, intent(in) :: n
    sq = n * n
  end function
end module shapes

program main
  use shapes, only: area, sq
  implicit none
  real, allocatable :: v(:)
  integer :: i, n = 4
  allocate(v(n), stat=i)
  v = [(real(i) ** 2, i = 1, n)]
  select case (sq(n))
  case (:0)
    print *, 'none'
  case (1:9, 16)
    print *, "small", &
             & area(v(1))
  case default
    stop 1
  end select
  outer: do i = 1, n
    if (v(i) > 4.0 .and. .not. v(i) >= 9.0) exit outer
  end do outer
  deallocate(v)
end program main
