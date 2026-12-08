C     Input/output is not modelled: READ gives nondeterministic values
C     and may meet the end of the file; output is discarded and succeeds
      PROGRAM IO
      INTEGER I, N, IOS, A(3)
      LOGICAL EX
      CHARACTER*20 FNAME
      OPEN (UNIT=10, FILE='DATA', STATUS='OLD', IOSTAT=IOS)
      IF (IOS .NE. 0) CALL FAIL(1)
      READ (10, *) N, (A(I), I = 1, 3)
      IF (I .NE. 4) CALL FAIL(2)
      WRITE (6, 100) N, (A(I), I = 1, 3)
  100 FORMAT (1X, 4I5)
      PRINT *, 'N = ', N
      INQUIRE (UNIT=10, EXIST=EX, NAME=FNAME)
      CLOSE (10)
      IF (N .EQ. 42) CALL FOUND
C     the end of the file may be reached, which END= reports
      READ (10, *, END=200, IOSTAT=IOS) N
      IF (IOS .EQ. -1) CALL FAIL(4)
      GO TO 300
  200 CALL ATEND
  300 CONTINUE
      END
