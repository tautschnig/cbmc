public class BoxReturn
{
  interface Source<T>
  {
    T get();
  }

  static long seven()
  {
    return 7;
  }

  // The lambda for BoxReturn::seven implements Object get() and boxes the
  // result with Long.valueOf; only a CONSTANT_MethodType of the bootstrap
  // method names java.lang.Long.
  public static void check()
  {
    Source s = (Source<Long>)BoxReturn::seven;
    s.get();
    assert s != null;
  }
}
