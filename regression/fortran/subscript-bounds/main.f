C     Each subscript must be within the bounds of its dimension
C     (F2023 9.5.3.1), also where the element is within the array; the
C     bounds of an adjustable array are those on entry (F2023 8.5.8.2)
      PROGRAM BOUND
      INTEGER A(2, 3), I, J
      I = 3
      J = 1
C     element (3, 1) is the fourth element of A, but 3 > 2
      A(I, J) = 1
      A(2, J) = 1
      CALL S(A, 2)
      END

      SUBROUTINE S(B, N)
      INTEGER B(N, *)
      N = 5
C     the last dimension of an assumed-size array has no upper bound
      B(1, 3) = 0
C     the first dimension has upper bound 2, not 5
      B(N, 1) = 0
      END
