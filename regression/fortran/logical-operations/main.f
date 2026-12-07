C     LOGICAL variables and operators (F77 6.4)
      PROGRAM LOGIC
      LOGICAL P, Q, R, T, LTEST
      LOGICAL*1 B
      P = .TRUE.
      Q = .FALSE.
      R = P .AND. .NOT. Q
      IF (.NOT. R) CALL FAIL(1)
      IF (P .EQV. Q) CALL FAIL(2)
      IF (.NOT. (P .NEQV. Q)) CALL FAIL(3)
      IF (.NOT. (P .XOR. Q)) CALL FAIL(4)
      T = Q .OR. 1 .LT. 2
      IF (.NOT. T) CALL FAIL(5)
      B = T
      IF (.NOT. B) CALL FAIL(6)
      IF (LTEST(.FALSE.)) CALL FAIL(7)
      END

      LOGICAL FUNCTION LTEST(X)
      LOGICAL X
      LTEST = X
      END
