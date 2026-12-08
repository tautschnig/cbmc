C     Procedures as actual arguments (F77 15.9.3.5): external functions
C     and subroutines, specific intrinsic functions, and dummy procedures
C     passed on, and a dummy procedure that only a statement function
C     references
      PROGRAM DUMPRO
      EXTERNAL TWICE, ADD1
      INTRINSIC IABS, SQRT
      INTEGER TWICE, APPLY, APPLY2, K
      REAL RAPPLY
      IF (APPLY(TWICE, 5) .NE. 10) CALL FAIL(1)
      IF (APPLY(IABS, -7) .NE. 7) CALL FAIL(2)
      IF (RAPPLY(SQRT, 16.0) .NE. 4.0) CALL FAIL(3)
      K = 1
      CALL CALLIT(ADD1, K)
      IF (K .NE. 2) CALL FAIL(4)
      CALL PASSON(ADD1, K)
      IF (K .NE. 3) CALL FAIL(5)
      IF (APPLY2(TWICE, 3) .NE. 12) CALL FAIL(6)
      END

      INTEGER FUNCTION TWICE(I)
      TWICE = 2 * I
      END

      SUBROUTINE ADD1(I)
      I = I + 1
      END

      INTEGER FUNCTION APPLY(F, I)
      INTEGER F
      APPLY = F(I)
      END

      INTEGER FUNCTION APPLY2(F, I)
      INTEGER F, G
      G(J) = F(J) + F(J)
      APPLY2 = G(I)
      END

      REAL FUNCTION RAPPLY(F, X)
      RAPPLY = F(X)
      END

      SUBROUTINE CALLIT(S, I)
      CALL S(I)
      END

      SUBROUTINE PASSON(S, I)
      EXTERNAL S
      CALL CALLIT(S, I)
      END
