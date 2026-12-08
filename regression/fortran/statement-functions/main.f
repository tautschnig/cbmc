C     Statement functions (F77 15.4), including one that uses another
C     and one whose dummy has the name of a variable, and one whose
C     actual arguments are variables with the names of its dummies
      PROGRAM STFUN
      INTEGER I, N, SQR, CUBE, J, K, DIFF
      REAL AREA, R, PI
      PARAMETER (PI = 3.0)
      SQR(I) = I * I
      CUBE(N) = N * SQR(N)
      AREA(R) = PI * R * R
      DIFF(J, K) = J - K
      I = 7
      IF (SQR(3) .NE. 9) CALL FAIL(1)
      IF (CUBE(I - 4) .NE. 27) CALL FAIL(2)
C     the variable I is not changed by the reference
      IF (I .NE. 7) CALL FAIL(3)
      IF (AREA(2.0) .NE. 12.0) CALL FAIL(4)
      J = 5
      K = 2
      IF (DIFF(K, J) .NE. -3) CALL FAIL(5)
      END
