! The length of a CHARACTER object must fit the target's ptrdiff_t, as
! gfortran requires; on x86_64 HUGE(0_8) is the largest length
program character_length_range
  implicit none
  character(len=int(huge(0_8), 16) + 1_16) :: c
  print *, len(c)
end program character_length_range
