C     Intrinsic functions of FORTRAN 77 (F77 15.10) and exponentiation
      PROGRAM INTRIN
      INTEGER I, J
      REAL X, Y
      DOUBLE PRECISION D
      IF (MOD(7, 3) .NE. 1 .OR. MOD(-7, 3) .NE. -1) CALL FAIL(1)
      IF (ABS(-3) .NE. 3 .OR. IABS(4) .NE. 4) CALL FAIL(2)
      IF (ABS(-2.5) .NE. 2.5) CALL FAIL(3)
      IF (ISIGN(3, -1) .NE. -3 .OR. SIGN(2.0, 1.) .NE. 2.0) CALL FAIL(4)
      IF (IDIM(5, 3) .NE. 2 .OR. IDIM(3, 5) .NE. 0) CALL FAIL(5)
      IF (MAX(1, 5, 3) .NE. 5 .OR. MIN0(4, -2) .NE. -2) CALL FAIL(6)
      IF (AMAX1(1.0, 2.5) .NE. 2.5) CALL FAIL(7)
      IF (INT(2.7) .NE. 2 .OR. INT(-2.7) .NE. -2) CALL FAIL(8)
      IF (NINT(2.5) .NE. 3 .OR. NINT(-2.5) .NE. -3) CALL FAIL(9)
      IF (AINT(-1.5) .NE. -1.0 .OR. ANINT(1.5) .NE. 2.0) CALL FAIL(10)
      IF (IFIX(3.9) .NE. 3 .OR. FLOAT(2) .NE. 2.0) CALL FAIL(11)
      D = DBLE(1.5)
      IF (D .NE. 1.5D0 .OR. SNGL(D) .NE. 1.5) CALL FAIL(12)
      IF (AMOD(5.5, 2.0) .NE. 1.5) CALL FAIL(13)
C     INTEGER ** INTEGER, including negative exponents
      I = 2
      J = 10
      IF (I ** J .NE. 1024) CALL FAIL(14)
      IF (I ** (-1) .NE. 0 .OR. (-1) ** (-3) .NE. -1) CALL FAIL(15)
      X = 2.0
      IF (X ** 3 .NE. 8.0 .OR. X ** (-2) .NE. 0.25) CALL FAIL(16)
C     the result of a mixed operation has the type of the REAL operand
      Y = 7 / 2 + 7 / 2.0
      IF (Y .NE. 6.5) CALL FAIL(17)
C     REAL values compare as IEEE numbers: -0.0 equals 0.0
      X = -0.0
      IF (X .NE. 0.0 .OR. .NOT. (X .EQ. 0.0)) CALL FAIL(18)
      IF (X) 10, 20, 10
   10 CALL FAIL(19)
   20 CONTINUE
      END
