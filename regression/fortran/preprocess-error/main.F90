program main
#ifndef __GFORTRAN__
#error "not gfortran"
#endif
#if __SIZEOF_POINTER__ == 8
#error "64-bit pointers"
#endif
end program main
