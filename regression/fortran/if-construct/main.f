C     Block IF statements (F77 11.6 to 11.9) and a branch to END IF
      PROGRAM IFS
      INTEGER I, N
      N = 0
      DO 10 I = 1, 4
        IF (I .EQ. 1) THEN
          N = N + 1
        ELSE IF (I .EQ. 2) THEN
          N = N + 10
        ELSE IF (I .EQ. 3) THEN
          GO TO 20
        ELSE
          N = N + 100
        END IF
        GO TO 10
   20   IF (N .GT. 0) THEN
          N = N + 1000
          GO TO 30
          CALL FAIL(1)
   30   END IF
   10 CONTINUE
      IF (N .NE. 1111) CALL FAIL(2)
      END
