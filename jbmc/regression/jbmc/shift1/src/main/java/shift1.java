class shift1
{
  public static void foo(int c, long x)
  {
    switch (c)
    {
    // shift by 1
    case 0:
      if (x ==
          0b00000000000000000000000000000101)
        assert ((int)x << 1) ==
          0b00000000000000000000000000001010;
      break;
    case 1:
      if (x ==
          0b00000000000000000000000000000101)
        assert ((int)x >> 1) ==
          0b00000000000000000000000000000010;
      break;
    case 2:
      if (x ==
          0b11111111111111111111111111111100)
        assert ((int)x >> 1) ==
          0b11111111111111111111111111111110;
      break;
    case 3:
      if (x ==
          0b11111111111111111111111111111100)
        assert ((int)x >>> 1) ==
          0b01111111111111111111111111111110;
      break;

    // <<: distances 0, width-1, width, width+1
    case 4:
      if (x ==
          0b00000000000000000000000000000001)
        assert ((int)x << 0) ==
          0b00000000000000000000000000000001;
      break;
    case 5:
      if (x ==
          0b00000000000000000000000000000001)
        assert ((int)x << 31) ==
          0b10000000000000000000000000000000;
      break;
    case 6:
      if (x ==
          0b00000000000000000000000000000001)
        assert ((int)x << 32) ==
          0b00000000000000000000000000000001;
      break;
    case 7:
      if (x ==
          0b00000000000000000000000000000001)
        assert ((int)x << 33) ==
          0b00000000000000000000000000000010;
      break;
    case 8:
      if (x ==
          0b0000000000000000000000000000000000000000000000000000000000000001L)
        assert (x << 0) ==
          0b0000000000000000000000000000000000000000000000000000000000000001L;
      break;
    case 9:
      if (x ==
          0b0000000000000000000000000000000000000000000000000000000000000001L)
        assert (x << 63) ==
          0b1000000000000000000000000000000000000000000000000000000000000000L;
      break;
    case 10:
      if (x ==
          0b0000000000000000000000000000000000000000000000000000000000000001L)
        assert (x << 64) ==
          0b0000000000000000000000000000000000000000000000000000000000000001L;
      break;
    case 11:
      if (x ==
          0b0000000000000000000000000000000000000000000000000000000000000001L)
        assert (x << 65) ==
          0b0000000000000000000000000000000000000000000000000000000000000010L;
      break;

    // >>: distances 0, width-1, width, width+1
    case 12:
      if (x ==
          0b10000000000000000000000000000000)
        assert ((int)x >> 0) ==
          0b10000000000000000000000000000000;
      break;
    case 13:
      if (x ==
          0b10000000000000000000000000000000)
        assert ((int)x >> 31) ==
          0b11111111111111111111111111111111;
      break;
    case 14:
      if (x ==
          0b10000000000000000000000000000000)
        assert ((int)x >> 32) ==
          0b10000000000000000000000000000000;
      break;
    case 15:
      if (x ==
          0b10000000000000000000000000000000)
        assert ((int)x >> 33) ==
          0b11000000000000000000000000000000;
      break;
    case 16:
      if (x ==
          0b1000000000000000000000000000000000000000000000000000000000000000L)
        assert (x >> 0) ==
          0b1000000000000000000000000000000000000000000000000000000000000000L;
      break;
    case 17:
      if (x ==
          0b1000000000000000000000000000000000000000000000000000000000000000L)
        assert (x >> 63) ==
          0b1111111111111111111111111111111111111111111111111111111111111111L;
      break;
    case 18:
      if (x ==
          0b1000000000000000000000000000000000000000000000000000000000000000L)
        assert (x >> 64) ==
          0b1000000000000000000000000000000000000000000000000000000000000000L;
      break;
    case 19:
      if (x ==
          0b1000000000000000000000000000000000000000000000000000000000000000L)
        assert (x >> 65) ==
          0b1100000000000000000000000000000000000000000000000000000000000000L;
      break;

    // >>>: distances 0, width-1, width, width+1
    case 20:
      if (x ==
          0b11111111111111111111111111111111)
        assert ((int)x >>> 0) ==
          0b11111111111111111111111111111111;
      break;
    case 21:
      if (x ==
          0b11111111111111111111111111111111)
        assert ((int)x >>> 31) ==
          0b00000000000000000000000000000001;
      break;
    case 22:
      if (x ==
          0b11111111111111111111111111111111)
        assert ((int)x >>> 32) ==
          0b11111111111111111111111111111111;
      break;
    case 23:
      if (x ==
          0b11111111111111111111111111111111)
        assert ((int)x >>> 33) ==
          0b01111111111111111111111111111111;
      break;
    case 24:
      if (x ==
          0b1111111111111111111111111111111111111111111111111111111111111111L)
        assert (x >>> 0) ==
          0b1111111111111111111111111111111111111111111111111111111111111111L;
      break;
    case 25:
      if (x ==
          0b1111111111111111111111111111111111111111111111111111111111111111L)
        assert (x >>> 63) ==
          0b0000000000000000000000000000000000000000000000000000000000000001L;
      break;
    case 26:
      if (x ==
          0b1111111111111111111111111111111111111111111111111111111111111111L)
        assert (x >>> 64) ==
          0b1111111111111111111111111111111111111111111111111111111111111111L;
      break;
    case 27:
      if (x ==
          0b1111111111111111111111111111111111111111111111111111111111111111L)
        assert (x >>> 65) ==
          0b0111111111111111111111111111111111111111111111111111111111111111L;
      break;

    // shift by -1
    case 28:
      assert ((int)x << -1) == ((int)x << 31);
      break;
    case 29:
      assert (x << -1) == (x << 63);
      break;
    case 30:
      assert ((int)x >> -1) == ((int)x >> 31);
      break;
    case 31:
      assert (x >> -1) == (x >> 63);
      break;
    case 32:
      assert ((int)x >>> -1) == ((int)x >>> 31);
      break;
    case 33:
      assert (x >>> -1) == (x >>> 63);
      break;

    default:
      // int: 5 bits mask
      assert ((int)x << c) == ((int)x << (c & 31));
      assert ((int)x >> c) == ((int)x >> (c & 31));
      assert ((int)x >>> c) == ((int)x >>> (c & 31));
      // long: 6 bits mask
      assert (x << c) == (x << (c & 63));
      assert (x >> c) == (x >> (c & 63));
      assert (x >>> c) == (x >>> (c & 63));
      break;
    }
  }

  // All operands are local constants, so that symex and the simplifier rather
  // than the SAT back end evaluate the shifts. The locals are not final, so
  // that javac does not fold the shifts.
  public static void constantOperands(int k)
  {
    int one = 1;
    int imin = Integer.MIN_VALUE;
    int im1 = -1;
    long lone = 1L;
    long lmin = Long.MIN_VALUE;
    long lm1 = -1L;
    int d32 = 32, d33 = 33, d64 = 64, d65 = 65, dm1 = -1;
    switch (k)
    {
    case 0: assert (one << d33) == 2; break;
    case 1: assert (imin >> d33) == 0xc0000000; break;
    case 2: assert (im1 >>> d33) == 0x7fffffff; break;
    case 3: assert (lone << d65) == 2L; break;
    case 4: assert (lmin >> d65) == 0xc000000000000000L; break;
    case 5: assert (lm1 >>> d65) == 0x7fffffffffffffffL; break;
    case 6: assert (one << dm1) == Integer.MIN_VALUE; break;
    case 7: assert (imin >> dm1) == -1; break;
    case 8: assert (im1 >>> dm1) == 1; break;
    case 9: assert (lone << dm1) == Long.MIN_VALUE; break;
    case 10: assert (lmin >> dm1) == -1L; break;
    case 11: assert (lm1 >>> dm1) == 1L; break;
    case 12: assert (imin >> d32) == imin; break;
    case 13: assert (im1 >>> d32) == -1; break;
    case 14: assert (lmin >> d64) == lmin; break;
    case 15: assert (lm1 >>> d64) == -1L; break;

    // byte, short and char are shifted as int, then narrowed (i2b, i2s, i2c)
    case 16:
    {
      byte b = -1;
      b >>>= d33;
      assert b == -1;
      break;
    }
    case 17:
    {
      char c = 0xffff;
      c >>= d33;
      assert c == 0x7fff;
      break;
    }
    case 18:
    {
      short s = 16;
      s >>= d33;
      assert s == 8;
      break;
    }

    // a long distance is narrowed to int (l2i) before the shift
    case 19:
    {
      long dl = 0x100000021L;
      assert (one << dl) == 2;
      break;
    }
    case 20:
    {
      long dl = 0x100000041L;
      assert (lmin >> dl) == 0xc000000000000000L;
      break;
    }
    case 21:
    {
      long dl = 0x100000021L;
      assert (im1 >>> dl) == 0x7fffffff;
      break;
    }

    default:
      break;
    }
  }
}
