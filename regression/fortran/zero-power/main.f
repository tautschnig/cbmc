C     An INTEGER zero raised to a negative power has no value
C     (F2023 10.1.5.2.4)
      PROGRAM ZPOW
      INTEGER I, J, K
      I = 0
      J = -1
      K = 2 ** J
      K = I ** 2
      K = I ** J
      END
