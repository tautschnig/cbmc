program main
  use counter, only: bump, total, n => count, limit, label
  implicit none
  if (n /= 0 .or. label /= 'start') call fail(1)
  call bump(4)
  call bump(5)
  if (total() /= 9 .or. n /= 9) call fail(2)
  call bump(limit)
  if (total() /= limit) call fail(3)
  label = 'end'
  call check
contains
  subroutine check
    use counter
    if (label /= 'end  ' .or. count /= 10) call fail(4)
  end subroutine check
end program main
