! Keyword arguments of intrinsic functions, which name the dummy
! arguments of F2023 Table 16.1, and KIND arguments, which give the
! kind of the result
program keywords
  implicit none
  integer, parameter :: dp = kind(0.0d0)
  complex(dp), parameter :: czero = cmplx(0.0d0, 0.0d0, kind=dp)
  complex(dp) :: z
  real(dp) :: x
  integer(8) :: n
  character(len=5) :: s
  x = 2.5d0
  z = cmplx(x, y=-1.0d0, kind=dp)
  if (real(z) /= 2.5d0 .or. aimag(z) /= -1.0d0) call fail(1)
  if (kind(z) /= dp .or. kind(czero) /= dp) call fail(2)
  if (kind(cmplx(x, x)) /= 4) call fail(3)
  n = int(x, kind=8)
  if (n /= 2_8 .or. kind(int(x, 8)) /= 8) call fail(4)
  if (nint(a=x) /= 3 .or. kind(nint(x, kind=2)) /= 2) call fail(5)
  if (kind(real(n, kind=dp)) /= dp .or. real(n, dp) /= 2.0d0) call fail(6)
  if (aint(x, kind=4) /= 2.0 .or. kind(anint(x, 4)) /= 4) call fail(7)
  s = 'hello'
  if (len(s, kind=8) /= 5_8 .or. kind(len(s, 8)) /= 8) call fail(8)
  if (index(substring='l', string=s) /= 3) call fail(9)
  if (mod(p=3, a=7) /= 1 .or. sign(b=-1.0, a=2.0) /= -2.0) call fail(10)
  if (ichar('A', kind=8) /= 65_8) call fail(11)
end program keywords
