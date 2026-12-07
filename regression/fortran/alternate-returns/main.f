C     Alternate returns (F77 15.8.3, obsolescent)
      PROGRAM ALTRET
      INTEGER N
      N = 0
      DO 30 I = 0, 3
        CALL PICK(I, *10, *20)
        N = N + 1
        GO TO 30
   10   N = N + 10
        GO TO 30
   20   N = N + 100
   30 CONTINUE
      IF (N .NE. 112) CALL FAIL(1)
      END

      SUBROUTINE PICK(K, *, *)
      IF (K .EQ. 0) RETURN
      RETURN K
      END
