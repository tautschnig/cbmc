! The intrinsic inquiry functions about types and the kind selection
! functions (F2023 16.9) in constant expressions (10.1.12), with the
! model numbers of 16.4. The values are gfortran's on x86_64, whose
! REAL(10) is x87 extended precision.
program inquiry
  implicit none
  integer, parameter :: dp = kind(0.0d0), sp = selected_real_kind(6)
  integer, parameter :: qp = selected_real_kind(p=30, r=300)
  integer, parameter :: i8 = selected_int_kind(18)
  integer, parameter :: none = selected_int_kind(40)
  integer(kind=i8) :: big
  real(dp) :: x
  real :: y
  character(len=3) :: s
  double precision, parameter :: one = 1.0d0, r = one / 4096
  ! inquiries about variables, whose values are not defined
  integer, parameter :: dy = digits(y), dx = digits(x), db = digits(big)
  integer, parameter :: ls = len(s)
  if (dp /= 8 .or. sp /= 4 .or. qp /= 16 .or. i8 /= 8 .or. none /= -1) &
    call fail(1)
  if (kind(big) /= 8 .or. kind(.true.) /= 4 .or. kind('a') /= 1) call fail(2)
  if (selected_real_kind(r=400) /= 10 .or. selected_real_kind(p=40) /= -1 &
      .or. selected_real_kind(40, 5000) /= -3 &
      .or. selected_real_kind(radix=10) /= -5) call fail(3)
  if (dy /= 24 .or. dx /= 53 .or. db /= 63 .or. ls /= 3 .or. &
      digits(1_1) /= 7) call fail(4)
  if (precision(y) /= 6 .or. precision(x) /= 15 .or. &
      precision(1.0_16) /= 33 .or. precision((1.0, 2.0)) /= 6) call fail(5)
  if (range(y) /= 37 .or. range(x) /= 307 .or. range(1.0_16) /= 4931) &
    call fail(6)
  if (range(1_1) /= 2 .or. range(1_2) /= 4 .or. range(1) /= 9 .or. &
      range(big) /= 18 .or. range(1_16) /= 38) call fail(7)
  if (maxexponent(y) /= 128 .or. minexponent(y) /= -125 .or. &
      maxexponent(x) /= 1024 .or. minexponent(x) /= -1021) call fail(8)
  if (huge(1) /= 2147483647 .or. huge(big) /= 9223372036854775807_8 .or. &
      bit_size(1) /= 32 .or. bit_size(big) /= 64 .or. radix(x) /= 2) &
    call fail(9)
  if (huge(y) /= 3.40282347e38 .or. tiny(y) /= 1.17549435e-38 .or. &
      epsilon(y) /= 1.19209290e-7) call fail(10)
  if (huge(x) /= 1.7976931348623157d308 .or. &
      tiny(x) /= 2.2250738585072014d-308 .or. &
      epsilon(x) /= 2.220446049250313d-16) call fail(11)
  if (r /= 2.44140625d-4) call fail(12)
  ! REAL(10): a 64-bit significand and the exponent range of REAL(16)
  if (selected_real_kind(18) /= 10 .or. kind(1.0_10) /= 10) call fail(13)
  if (digits(1.0_10) /= 64 .or. precision(1.0_10) /= 18 .or. &
      range(1.0_10) /= 4931 .or. maxexponent(1.0_10) /= 16384 .or. &
      minexponent(1.0_10) /= -16381) call fail(14)
  if (epsilon(1.0_10) /= 2.0_10**(-63)) call fail(15)
end program inquiry
