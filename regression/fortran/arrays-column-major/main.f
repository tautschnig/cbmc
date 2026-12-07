C     Array elements are in column-major order (F77 5.4.3), with any
C     lower bounds
      PROGRAM ARRAYS
      INTEGER M(2, 3), V(6), B(-1:1, 0:1)
      INTEGER I, J, K
      DO 10 J = 1, 3
      DO 10 I = 1, 2
        M(I, J) = 10 * I + J
   10 CONTINUE
      CALL FLAT(M, V)
      IF (V(1) .NE. 11 .OR. V(2) .NE. 21 .OR. V(3) .NE. 12) CALL FAIL(1)
      IF (V(6) .NE. 23) CALL FAIL(2)
      K = 0
      DO 20 J = 0, 1
      DO 20 I = -1, 1
        K = K + 1
        B(I, J) = K
   20 CONTINUE
      IF (B(-1, 0) .NE. 1 .OR. B(1, 1) .NE. 6) CALL FAIL(3)
      IF (B(0, 1) .NE. 5) CALL FAIL(4)
      END

C     copies a 2 by 3 array, which it receives as a vector
      SUBROUTINE FLAT(X, Y)
      INTEGER X(6), Y(*)
      DO 10 I = 1, 6
        Y(I) = X(I)
   10 CONTINUE
      END
