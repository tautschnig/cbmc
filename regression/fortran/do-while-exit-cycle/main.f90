! DO WHILE, DO without control, and EXIT and CYCLE (Fortran 90)
program loops
  implicit none
  integer :: i, j, n
  n = 0
  i = 0
  do while (i < 5)
    i = i + 1
    if (mod(i, 2) == 0) cycle
    n = n + i
  end do
  if (n /= 9) call fail(1)
  n = 0
  outer: do i = 1, 3
    j = 0
    do
      j = j + 1
      if (j > i) cycle outer
      if (i == 3) exit outer
      n = n + 1
    end do
  end do outer
  if (n /= 3 .or. i /= 3) call fail(2)
end program loops
