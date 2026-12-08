C     DATA statements (F77 9) give initial values, with repeat factors
C     and implied DO lists
      PROGRAM DATAS
      INTEGER I, N, A(5), B(2, 2)
      REAL X
      LOGICAL L
      CHARACTER*5 W, V*3
      DATA N /3/, X /2.5/, L /.TRUE./
C     a substring, and a value padded to the length of the variable
      DATA W(2:3) /'XY'/, V /'P'/
      DATA A /2*1, 3*7/
      DATA (B(I, I), I = 1, 2) /10, 20/, B(1, 2) /12/
      IF (N .NE. 3 .OR. X .NE. 2.5 .OR. .NOT. L) CALL FAIL(1)
      IF (A(1) .NE. 1 .OR. A(2) .NE. 1 .OR. A(5) .NE. 7) CALL FAIL(2)
      IF (B(1, 1) .NE. 10 .OR. B(2, 2) .NE. 20) CALL FAIL(3)
      IF (B(1, 2) .NE. 12) CALL FAIL(4)
      IF (W(2:3) .NE. 'XY' .OR. V .NE. 'P  ') CALL FAIL(6)
C     a variable with an initial value is saved
      CALL COUNT
      CALL COUNT
      END

      SUBROUTINE COUNT
      INTEGER CALLS
      DATA CALLS /0/
      CALLS = CALLS + 1
      IF (CALLS .GT. 2) CALL FAIL(5)
      END
