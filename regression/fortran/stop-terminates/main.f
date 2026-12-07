C     STOP in a subroutine terminates the program (F77 11.12)
      PROGRAM STOPS
      CALL QUIT
      CALL FAIL(1)
      END

      SUBROUTINE QUIT
      STOP 1
      END
