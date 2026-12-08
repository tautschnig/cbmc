C     Specification expressions convert once the specification part has
C     given each object its storage (F2023 10.1.11, 8.10.2.1): bounds
C     and lengths that refer to an object of a common block that a later
C     statement declares, and bounds that refer to the elements of a
C     dummy array declared later, and a length that inquires about the
C     length a dummy argument assumes
      SUBROUTINE S(A, C, IB, GRID, TOTAL)
      INTEGER N, TOTAL
      REAL A(N)
      CHARACTER*(N) C, T
      REAL W(N)
      INTEGER GRID(IB(1):IB(2))
      INTEGER IB(2)
      COMMON /SIZES/ N
      T = 'abcdef'
      W(N) = A(N) + 1.0
C     the bounds and lengths do not change with N (F2023 8.3p2)
      N = 1
      TOTAL = LEN(C) + LEN(T) + GRID(IB(2))
      IF (T(3:3) .NE. 'c') TOTAL = -1
      IF (W(3) .NE. 4.0) TOTAL = -2
      END

      SUBROUTINE S2(C, N)
      CHARACTER*(*) C
      CHARACTER*(LEN(C)) T
      T = C
      N = LEN(T)
      IF (T .NE. 'abcd') N = -1
      END

      PROGRAM P
      INTEGER N, TOTAL, IB(2), GRID(5)
      REAL A(3)
      CHARACTER*3 C
      COMMON /SIZES/ N
      N = 3
      A(3) = 3.0
      IB(1) = 2
      IB(2) = 6
      GRID(5) = 7
      CALL S(A, C, IB, GRID, TOTAL)
      IF (TOTAL .NE. 13) CALL FAIL(1)
      CALL S2('abcd', N)
      IF (N .NE. 4) CALL FAIL(2)
      END
