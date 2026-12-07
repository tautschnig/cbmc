C     EQUIVALENCE (F77 8.2): objects share storage, also when one of
C     them is in a common block, which the class then extends
      PROGRAM EQUIV
      INTEGER I, J, A(4), B(2), K(3)
      REAL R
      COMMON /BLK/ K
      EQUIVALENCE (I, J), (A(3), B(1))
      EQUIVALENCE (K(3), L(1))
      INTEGER L(2)
      I = 5
      IF (J .NE. 5) CALL FAIL(1)
      A(4) = 7
      B(1) = 9
      IF (B(2) .NE. 7 .OR. A(3) .NE. 9) CALL FAIL(2)
      L(2) = 11
      CALL CHECK
      END

      SUBROUTINE CHECK
      INTEGER M(4)
      COMMON /BLK/ M
      IF (M(4) .NE. 11) CALL FAIL(3)
      END
