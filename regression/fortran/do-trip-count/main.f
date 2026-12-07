C     The iteration count of a DO loop (F77 11.10.3) is established
C     before the first iteration: MAX(INT((m2 - m1 + m3) / m3), 0)
      PROGRAM DOLOOP
      INTEGER I, N, K
      REAL X
C     zero-trip loop: the body is not executed, I is m1
      N = 0
      DO 10 I = 5, 1
        N = N + 1
   10 CONTINUE
      IF (N .NE. 0 .OR. I .NE. 5) CALL FAIL(1)
C     negative step
      N = 0
      DO 20 I = 10, 1, -3
        N = N + I
   20 CONTINUE
      IF (N .NE. 22 .OR. I .NE. -2) CALL FAIL(2)
C     changing the bound in the body does not change the count
      K = 3
      N = 0
      DO 30 I = 1, K
        K = 10
        N = N + 1
   30 CONTINUE
      IF (N .NE. 3) CALL FAIL(3)
C     a REAL DO variable (deleted in Fortran 95)
      N = 0
      DO 40 X = 0.5, 2.0, 0.5
        N = N + 1
   40 CONTINUE
      IF (N .NE. 4) CALL FAIL(4)
C     nested loops sharing a terminal statement
      N = 0
      DO 50 I = 1, 3
      DO 50 K = 1, 4
   50 N = N + 1
      IF (N .NE. 12) CALL FAIL(5)
C     a branch to the terminal statement continues the loop
      N = 0
      DO 60 I = 1, 4
        IF (I .EQ. 2) GO TO 60
        N = N + 1
   60 CONTINUE
      IF (N .NE. 3) CALL FAIL(6)
      END
