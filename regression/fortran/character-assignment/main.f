C     CHARACTER assignment pads with blanks or truncates (F77 10.4)
      PROGRAM CHARS
      CHARACTER*4 A
      CHARACTER*2 B
      CHARACTER C*6, D
      DATA D /'Z'/
      A = 'AB'
      B = 'XYZ'
      C = A
      CALL CHECK(A, B, C, D)
      END

      SUBROUTINE CHECK(A, B, C, D)
      CHARACTER*4 A
      CHARACTER*2 B
      CHARACTER*6 C
      CHARACTER*1 D
      CALL BYTES(A, 4)
      CALL BYTES(B, 2)
      CALL BYTES(C, 6)
      CALL BYTES(D, 1)
      END
