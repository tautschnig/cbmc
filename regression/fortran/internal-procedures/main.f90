! Internal procedures access the entities of their host (F2023 19.5.1.4)
program host
  implicit none
  integer :: n, k
  n = 1
  call add(2)
  if (n /= 3) call fail(1)
  k = twice(n)
  if (k /= 6) call fail(2)
  call outer(5, k)
  if (k /= 15) call fail(3)
contains
  subroutine add(m)
    integer, intent(in) :: m
    n = n + m
  end subroutine add
  integer function twice(i)
    integer, intent(in) :: i
    twice = 2 * i
  end function twice
end program host

subroutine outer(a, r)
  implicit none
  integer, intent(in) :: a
  integer, intent(out) :: r
  integer :: scale
  scale = 3
  r = scaled()
contains
  integer function scaled()
    ! a and scale are those of the host
    scaled = a * scale
  end function scaled
end subroutine outer
