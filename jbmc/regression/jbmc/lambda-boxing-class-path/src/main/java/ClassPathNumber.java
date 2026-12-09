public class ClassPathNumber
{
  interface Sink<T>
  {
    void accept(T t);
  }

  static long seen;

  static void record(long x)
  {
    seen = x;
  }

  // The lambda for ClassPathNumber::record unboxes its argument with
  // Number.longValue. No class file refers to java.lang.Number, but the
  // class path has one: its longValue (42) must be used, not a stub's
  // nondeterministic result.
  public static void check(Object x)
  {
    Sink s = (Sink<Long>)ClassPathNumber::record;
    s.accept(x);
    assert seen == 42;
  }
}
