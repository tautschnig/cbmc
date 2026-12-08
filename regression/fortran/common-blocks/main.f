C     Objects in common blocks are storage associated (F77 8.3.4): the
C     units may declare a block with different objects
      PROGRAM COMMN
      INTEGER I, J, K(3)
      REAL R
      COMMON /BLK/ I, J, K
      COMMON R
      I = 1
      J = 2
      K(1) = 3
      K(2) = 4
      K(3) = 5
      R = 1.5
      CALL CHECK
      IF (J .NE. 20) CALL FAIL(2)
      END

      SUBROUTINE CHECK
      INTEGER L(5)
      REAL S, T
      COMMON /BLK/ L
C     blank common may be longer in another unit (F2023 8.10.2.5)
      COMMON // S, T
      IF (L(1) .NE. 1 .OR. L(4) .NE. 4 .OR. L(5) .NE. 5) CALL FAIL(1)
      IF (S .NE. 1.5) CALL FAIL(3)
      L(2) = 20
      END
