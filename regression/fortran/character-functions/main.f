C     CHARACTER functions, of declared and of assumed length (F77 15.5.1)
      PROGRAM CHFUN
      CHARACTER*4 UPTO, REV
      CHARACTER*6 R
      R = UPTO('AB')
      IF (R .NE. 'AB--  ') CALL FAIL(1)
      IF (REV('WXYZ') .NE. 'ZYXW') CALL FAIL(2)
      IF (UPTO('ABCDEF') .NE. 'ABCD') CALL FAIL(3)
      END

      CHARACTER*4 FUNCTION UPTO(S)
      CHARACTER*(*) S
      UPTO = S // '----'
      END

C     the length of the result is that of the reference
      FUNCTION REV(S)
      CHARACTER*(*) REV, S
      DO 10 I = 1, LEN(REV)
        REV(I:I) = S(LEN(S) - I + 1:LEN(S) - I + 1)
   10 CONTINUE
      END
