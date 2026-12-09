public class UnboxNumber
{
  interface Sink<T>
  {
    void accept(T t);
  }

  static void record(long x)
  {
  }

  // The lambda for UnboxNumber::record implements accept(Object) and unboxes
  // its argument with Number.longValue. No class file refers to
  // java.lang.Number (raw types keep java.lang.Long out of the local variable
  // type table too).
  public static void check(Object x)
  {
    Sink s = (Sink<Long>)UnboxNumber::record;
    s.accept(x);
    assert s != null;
  }
}
