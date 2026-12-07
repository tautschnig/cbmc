C     Input/output is not modelled: READ gives nondeterministic values,
C     output is discarded, and the statements succeed
      PROGRAM IO
      INTEGER I, N, IOS, A(3)
      LOGICAL EX
      OPEN (UNIT=10, FILE='DATA', STATUS='OLD', IOSTAT=IOS)
      IF (IOS .NE. 0) CALL FAIL(1)
      READ (10, *) N, (A(I), I = 1, 3)
      IF (I .NE. 4) CALL FAIL(2)
      WRITE (6, 100) N, (A(I), I = 1, 3)
  100 FORMAT (1X, 4I5)
      PRINT *, 'N = ', N
      INQUIRE (UNIT=10, EXIST=EX)
      CLOSE (10)
      IF (N .EQ. 42) CALL FOUND
      END
