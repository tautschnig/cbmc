public class BoxParameter
{
  interface IntSink
  {
    void accept(int i);
  }

  static void record(Object o)
  {
  }

  // The lambda for BoxParameter::record implements accept(int) and boxes its
  // argument with Integer.valueOf. No class file refers to java.lang.Integer.
  public static void check(int i)
  {
    IntSink s = BoxParameter::record;
    s.accept(i);
    assert s != null;
  }
}
