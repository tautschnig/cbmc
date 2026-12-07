C     A check that fails is found, with a trace that shows the values
      PROGRAM WRONG
      INTEGER I, N
      N = 0
      DO 10 I = 1, 10
        N = N + I
   10 CONTINUE
      IF (N .NE. 50) CALL FAIL(1)
      END
