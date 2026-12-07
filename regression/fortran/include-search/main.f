C     INCLUDE lines are searched for as gfortran does: in the directory
C     of this file, also for the INCLUDE line in sub/y.fi, then in the
C     directories given with -I
      PROGRAM MAIN
      INCLUDE 'sub/y.fi'
      INCLUDE 'w.fi'
      END
