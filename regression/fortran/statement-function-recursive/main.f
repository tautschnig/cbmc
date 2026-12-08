C     A statement function shall not reference itself, directly or
C     indirectly (F2023 C1586)
      PROGRAM RECSF
      INTEGER I, F, G
      F(I) = G(I) + 1
      G(I) = F(I) - 1
      PRINT *, F(1)
      END
