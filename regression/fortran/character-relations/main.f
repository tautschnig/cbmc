C     CHARACTER relations, concatenation, substrings and intrinsics
      PROGRAM CHREL
      CHARACTER*4 A, B
      CHARACTER*6 C
      CHARACTER*1 D
      A = 'AB'
      B = 'AB  '
      IF (A .NE. B .OR. .NOT. (A .EQ. 'AB')) CALL FAIL(1)
      IF (.NOT. ('ABC' .LT. 'ABD') .OR. 'B' .LE. 'AZ') CALL FAIL(2)
      IF ('A' .GT. 'A ' .OR. .NOT. ('A' .GE. 'A ')) CALL FAIL(3)
      C = A(1:2) // 'XYZW'
      IF (C .NE. 'ABXYZW') CALL FAIL(4)
      C(3:4) = '12'
      IF (C(1:4) .NE. 'AB12' .OR. C(5:) .NE. 'ZW') CALL FAIL(5)
      I = 2
      D = C(I:I)
      IF (D .NE. 'B') CALL FAIL(6)
      IF (ICHAR('A') .NE. 65 .OR. LEN(C) .NE. 6) CALL FAIL(7)
      IF (.NOT. LLT('A', 'B') .OR. CHAR(66) .NE. 'B') CALL FAIL(8)
      END
