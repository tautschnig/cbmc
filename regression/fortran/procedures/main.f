C     Arguments are passed by reference; an expression is passed as a
C     temporary; an array element starts an array (sequence association)
      PROGRAM PROCS
      INTEGER I, J, A(5), ISUM
      REAL F, Y
      EXTERNAL F
      I = 1
      CALL INCR(I)
      IF (I .NE. 2) CALL FAIL(1)
C     the temporary of an expression is incremented, not J
      J = 5
      CALL INCR((J))
      CALL INCR(J + 0)
      IF (J .NE. 5) CALL FAIL(2)
      DO 10 I = 1, 5
        A(I) = I
   10 CONTINUE
      IF (ISUM(A, 5) .NE. 15) CALL FAIL(3)
      IF (ISUM(A(3), 3) .NE. 12) CALL FAIL(4)
      Y = F(2.0)
      IF (Y .NE. 5.0) CALL FAIL(5)
C     a function whose type is implied by its name
      IF (KTWICE(21) .NE. 42) CALL FAIL(6)
      END

      SUBROUTINE INCR(K)
      K = K + 1
      END

C     an adjustable array and an assumed-size array
      INTEGER FUNCTION ISUM(V, N)
      INTEGER V(N)
      ISUM = 0
      DO 10 I = 1, N
        ISUM = ISUM + V(I)
   10 CONTINUE
      RETURN
      END

      REAL FUNCTION F(X)
      F = X * X + 1.0
      END

      FUNCTION KTWICE(K)
      KTWICE = 2 * K
      END
