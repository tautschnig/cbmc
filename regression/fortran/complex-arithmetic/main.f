C     COMPLEX values (F77 4.6, 6.1): arithmetic, conversion, relations
C     and intrinsic functions
      PROGRAM CPLX
      COMPLEX A, B, C
      DOUBLE COMPLEX D
      REAL X
      COMPLEX P(2)
      DATA P /(1.0, 2.0), (3, -4)/
      A = (1.0, 2.0)
      B = (3.0, -1.0)
      C = A + B
      IF (C .NE. (4.0, 1.0)) CALL FAIL(1)
      C = A * B
      IF (C .NE. (5.0, 5.0)) CALL FAIL(2)
      C = C / B
      IF (REAL(C) .NE. 1.0 .OR. AIMAG(C) .NE. 2.0) CALL FAIL(3)
      C = A - 1
      IF (C .NE. (0.0, 2.0) .OR. -C .NE. (0.0, -2.0)) CALL FAIL(4)
      IF (CONJG(A) .NE. (1.0, -2.0)) CALL FAIL(5)
      IF (CMPLX(2.0, 3.0) .NE. (2.0, 3.0)) CALL FAIL(6)
      X = A
      IF (X .NE. 1.0) CALL FAIL(7)
      IF (A ** 2 .NE. (-3.0, 4.0)) CALL FAIL(8)
      IF (ABS((3.0, 4.0)) .NE. 5.0) CALL FAIL(9)
      D = A
      IF (D .NE. (1.0D0, 2.0D0)) CALL FAIL(10)
      IF (P(2) .NE. (3.0, -4.0) .OR. P(1) .NE. A) CALL FAIL(11)
      END
