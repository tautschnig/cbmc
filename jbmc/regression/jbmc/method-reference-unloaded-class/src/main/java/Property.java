public class Property
{
  interface StringFunction
  {
    String apply(String s);
  }

  // A method reference to a static method of a class that is not on the
  // class path, and that no call instruction refers to.
  public static void check(String key)
  {
    StringFunction f = System::getProperty;
    f.apply(key);
    assert f != null;
  }
}
