C     FORTRAN 77 fixed source form (F2023 6.3.3): labels in columns 1-5,
C     continuation in column 6, text after column 72 ignored, and
C     blanks without significance outside character context.
      PROGRAM MAIN
      IMPLICIT DOUBLE PRECISION (A-H, O-Z)
      INTEGER N, K(10)
      CHARACTER*8 NAME
      COMMON /BLK/ N, Y
      EQUIVALENCE (K(1), M)
      DATA K /10*0/, NAME /'ABC'/
      F(T) = T * T + 1.D0
      DO 10 I = 1.10
      D O 20 I = 1, 1 0
        K(I) = I *                                                      00000010
     1         2
   20 CONTINUE
      IF (Y) 30, 40, 30
   30 GO TO (40, 40), N
   40 CALL XERROR(26HABNORMAL RETURN FROM DQAG ,26)
      WRITE (6, 100) (K(I), I = 1, 10)
  100 FORMAT (1X, 5HK IS , 10I3)
      IF(X.GT.1.E5.AND.N.EQ.1)GOTO10
      END
