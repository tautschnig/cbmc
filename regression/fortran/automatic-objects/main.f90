! Automatic objects (F2023 8.3.1): local arrays and CHARACTER variables
! whose bounds or length depend on dummy arguments, fixed on entry
subroutine s(n, total)
  implicit none
  integer, intent(in) :: n
  integer, intent(out) :: total
  integer :: work(n), m(2, n), i
  character(len=n) :: text
  do i = 1, n
    work(i) = i
    m(2, i) = 2 * i
  end do
  text = 'abcdefgh'
  total = sum3(work) + m(2, n)
  if (len(text) /= n .or. text(n:n) /= 'c') total = -1
contains
  integer function sum3(v)
    integer, intent(in) :: v(*)
    sum3 = v(1) + v(2) + v(3)
  end function sum3
end subroutine s

program p
  integer :: t
  call s(3, t)
  if (t /= 12) call fail(1)
end program p
