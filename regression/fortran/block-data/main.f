C     BLOCK DATA (F77 16) gives objects in named common blocks initial
C     values; so may DATA for an equivalence class
      PROGRAM BLKDAT
      INTEGER I, J, K(3)
      REAL X
      COMMON /CONST/ I, X, K
      INTEGER M, N(2)
      EQUIVALENCE (M, N(2))
      DATA N /5, 6/
      IF (I .NE. 7 .OR. X .NE. 2.5) CALL FAIL(1)
C     K(1) and K(2) are undefined: they have no initial value
      IF (K(3) .NE. 9) CALL FAIL(2)
      IF (M .NE. 6) CALL FAIL(3)
      CALL OTHER
      END

      SUBROUTINE OTHER
      INTEGER L(5)
      COMMON /CONST/ L
      IF (L(5) .NE. 9) CALL FAIL(4)
      END

      BLOCK DATA INIT
      INTEGER I, K(3)
      REAL X
      COMMON /CONST/ I, X, K
      DATA I /7/, X /2.5/, K(3) /9/
      END
