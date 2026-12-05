public class Boxing
{
  interface LongFunction
  {
    Long apply(Long x);
  }

  static long twice(long x)
  {
    return 2 * x;
  }

  // The lambda for Boxing::twice unboxes its argument (Long.longValue) and
  // boxes the result (Long.valueOf). No call instruction refers to
  // Long.valueOf, and java.lang.Long is not on the class path.
  public static void check(Long x)
  {
    LongFunction f = Boxing::twice;
    f.apply(x);
    assert f != null;
  }
}
