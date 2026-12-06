! gfortran -cpp defines neither the C compiler's architecture macros
! nor, with 32-bit pointers, _LP64
program main
#if defined(__x86_64__) || defined(__i386__) || defined(__amd64__)
  print *, 'x86 macro'
#endif
#if defined(__aarch64__) || defined(__arm__)
  print *, 'arm macro'
#endif
#if defined(_LP64) || defined(__LP64__)
  print *, 'LP64 macro'
#endif
#ifdef __GFORTRAN__
  print *, 'gfortran'
#endif
end program main
