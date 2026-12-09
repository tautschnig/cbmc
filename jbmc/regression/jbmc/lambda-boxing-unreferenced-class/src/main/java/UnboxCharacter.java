public class UnboxCharacter
{
  interface Sink<T>
  {
    void accept(T t);
  }

  static void record(char c)
  {
  }

  // The lambda unboxes its argument with Character.charValue; only a
  // CONSTANT_MethodType of the bootstrap method names java.lang.Character.
  public static void check(Object x)
  {
    Sink s = (Sink<Character>)UnboxCharacter::record;
    s.accept(x);
    assert s != null;
  }
}
