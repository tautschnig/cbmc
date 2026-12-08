C     ENTRY statements (F77 15.7): entry points with their own dummies
C     and alternate returns share the local variables of the subprogram;
C     the result variables of a function's entries are associated
      PROGRAM ENTRYS
      INTEGER K, TOTAL, ADDTO, SQUARE
      REAL HALF, RHALF
      CALL RESET
      CALL ADD(3)
      CALL ADD(4)
      CALL GET(K)
      IF (K .NE. 7) CALL FAIL(1)
      CALL PICK(1, *10, *20)
      CALL FAIL(2)
   10 CALL FAIL(3)
   20 IF (ADDTO(5) .NE. 12 .OR. TOTAL() .NE. 12) CALL FAIL(4)
      IF (SQUARE(3) .NE. 9) CALL FAIL(5)
      IF (HALF(3.0) .NE. 1.5 .OR. RHALF(4) .NE. 2.0) CALL FAIL(6)
      END

      SUBROUTINE RESET
      INTEGER N, M
      SAVE N
      N = 0
      RETURN
      ENTRY ADD(M)
      N = N + M
      RETURN
      ENTRY GET(M)
      M = N
      RETURN
      ENTRY PICK(M, *, *)
      RETURN M + 1
      END

      INTEGER FUNCTION ADDTO(I)
C     TOTAL has the type of ADDTO, so the two are the same variable
      INTEGER S, TOTAL
      SAVE S
      DATA S /7/
      S = S + I
      ENTRY TOTAL()
      ADDTO = S
      END

      INTEGER FUNCTION SQUARE(I)
      SQUARE = I * I
      END

      FUNCTION HALF(X)
      HALF = X / 2
      RETURN
      ENTRY RHALF(J)
      RHALF = J / 2.0
      END
