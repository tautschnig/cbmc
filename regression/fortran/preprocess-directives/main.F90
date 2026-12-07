! the C preprocessor passes #pragma and #ident on; like gfortran, CBMC
! warns and ignores them, also in INCLUDE'd files, which it does not
! preprocess
#pragma omp parallel
#ident "main"
program main
  include 'decls.fi'
  x = 1.0
end program main
