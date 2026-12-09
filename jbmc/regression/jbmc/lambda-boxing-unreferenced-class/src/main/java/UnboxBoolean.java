public class UnboxBoolean
{
  interface Sink<T>
  {
    void accept(T t);
  }

  static void record(boolean b)
  {
  }

  // The lambda unboxes its argument with Boolean.booleanValue; only a
  // CONSTANT_MethodType of the bootstrap method names java.lang.Boolean.
  public static void check(Object x)
  {
    Sink s = (Sink<Boolean>)UnboxBoolean::record;
    s.accept(x);
    assert s != null;
  }
}
