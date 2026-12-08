! LEN_TRIM is a standard intrinsic function (F2023 16.9.123), which a
! reference names when the program does not declare it otherwise
! (15.5.5.4); it is not an external function len_trim_
program p
  character(len=8) :: s
  s = 'ab'
  n = len_trim(s)
end program p
