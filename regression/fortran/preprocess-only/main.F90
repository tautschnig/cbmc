! --preprocess prints the output of the C preprocessor, with line
! markers, as for C
#define KIND 8
program main
  real(KIND) :: x
#ifdef __GFORTRAN__
  x = 1.0
#endif
end program main
