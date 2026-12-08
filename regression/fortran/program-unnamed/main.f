      IMPLICIT NONE
      INTEGER I(4)
      DATA I / 4 * 0 /
      I(2) = 5
      IF (I(1) + I(2) .NE. 5) CALL FAIL(1)
      END
