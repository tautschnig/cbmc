C     Variables are undefined until they are defined (F2023 19.6): also
C     those with the SAVE attribute and those in common blocks
      PROGRAM UNDEF
      INTEGER K(2), N
      COMMON /BLK/ K
      DATA N /1/
      CALL S
      IF (K(2) .EQ. 12345) CALL FOUND
      END

      SUBROUTINE S
      INTEGER L
      SAVE L
      IF (L .EQ. -7) CALL FOUND
      END
