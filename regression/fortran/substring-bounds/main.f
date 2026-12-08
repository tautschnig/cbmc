C     The starting and ending points of a substring are within the string
C     unless the substring is empty (F2023 9.4.1)
      PROGRAM SUBBND
      CHARACTER*4 S
      S = 'ABCD'
      I = 3
      J = 5
      IF (S(I:I) .NE. 'C') CALL FAIL
      IF (S(J:I) .NE. '') CALL FAIL
      IF (S(I:J) .EQ. 'CD') CALL FAIL
      END
