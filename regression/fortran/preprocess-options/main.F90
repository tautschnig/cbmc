! -U removes a macro given with -D, or one of gfortran's; --include
! reads a file before the source, as for C
program main
#if defined(FOO) || defined(__GFORTRAN__)
  print *, 'undefined macro still defined'
#endif
#ifdef FROM_INCLUDE
  print *, FROM_INCLUDE
#endif
end program main
