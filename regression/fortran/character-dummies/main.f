C     CHARACTER dummies of assumed length take the length of the actual
C     argument (F77 5.1.1.2); a substring is passed by reference
      PROGRAM CHDUM
      CHARACTER*8 A
      CHARACTER*3 B(2)
      CHARACTER*(*) GREET
      PARAMETER (GREET = 'HELLO')
      A = 'ABCDEFGH'
      CALL SETX(A(3:4))
      IF (A .NE. 'ABXXEFGH') CALL FAIL(1)
      CALL CHECKL(GREET, 5)
      CALL CHECKL(A // GREET, 13)
      B(1) = 'PQR'
      B(2) = 'STU'
      CALL CHECKL(B, 3)
      CALL SHIFT(A)
      IF (A .NE. 'BXXEFGH ') CALL FAIL(2)
      IF (INDEX(A, 'EF') .NE. 4 .OR. INDEX(A, 'Z') .NE. 0) CALL FAIL(3)
      N = 3
      IF (A(N:N+1) .NE. 'XE' .OR. A(N+1:N) .NE. '') CALL FAIL(4)
      END

      SUBROUTINE SETX(S)
      CHARACTER*(*) S
      S = 'XXXXXX'
      END

      SUBROUTINE CHECKL(S, N)
      CHARACTER*(*) S
      IF (LEN(S) .NE. N) CALL FAIL(10)
      END

C     an assignment whose value overlaps the variable (F2023 10.2.1.3)
      SUBROUTINE SHIFT(S)
      CHARACTER*(*) S
      S = S(2:)
      END
