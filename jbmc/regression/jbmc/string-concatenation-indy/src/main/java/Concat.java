public class Concat
{
  // invokedynamic makeConcatWithConstants with the recipe "k=\1"
  public static void notNull(int k)
  {
    String s = "k=" + k;
    assert s != null;
  }

  // the recipe "\1/\1": two arguments and a constant between them
  public static void strings(String a, String b)
  {
    String s = a + "/" + b;
    assert s.startsWith(a);
    assert s.endsWith(b);
    assert s.length() == a.length() + 1 + b.length();
  }

  public static void stringsWrong(String a, String b)
  {
    String s = a + "/" + b;
    assert s.length() == a.length() + b.length();
  }

  // StringBuilder.append(char) and append(boolean) have models in the
  // models library
  public static void primitives(char c, boolean z)
  {
    String s = "" + c + z;
    assert s.charAt(0) == c;
    assert s.length() == (z ? 5 : 6);
  }
}
