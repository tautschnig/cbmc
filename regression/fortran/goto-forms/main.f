C     Unconditional, computed and assigned GO TO, and arithmetic IF
      PROGRAM GOTOS
      INTEGER I, J, K, L
      REAL R
      J = 0
      DO 30 I = 0, 4
        GO TO (10, 20, 10), I
C       I out of range: no branch
        J = J + 100
        GO TO 30
   10   J = J + 1
        GO TO 30
   20   J = J + 10
   30 CONTINUE
      IF (J .NE. 212) CALL FAIL(1)
C     arithmetic IF on INTEGER and REAL values
      K = 0
      DO 70 I = -1, 1
        R = I * 0.5
        IF (R) 40, 50, 60
   40   K = K + 1
        GO TO 70
   50   K = K + 10
        GO TO 70
   60   K = K + 100
   70 CONTINUE
      IF (K .NE. 111) CALL FAIL(2)
      IF (I - 2) 80, 90, 80
   80 CALL FAIL(3)
C     assigned GO TO, with and without a list
   90 ASSIGN 100 TO L
      GO TO L, (90, 100)
      CALL FAIL(4)
  100 ASSIGN 110 TO L
      GO TO L
      CALL FAIL(5)
  110 CONTINUE
      END
