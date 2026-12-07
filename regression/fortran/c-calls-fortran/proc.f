      INTEGER FUNCTION TWICE(K)
      TWICE = 2 * K
      END

      SUBROUTINE SCALE(V, N)
      REAL V(N)
      DO 10 I = 1, N
        V(I) = 2.0 * V(I)
   10 CONTINUE
      END
