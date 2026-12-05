public class Strings1
{
  // F7: string concatenation assigned back to its first operand
  public static String join(String[] parts)
  {
    String s = "";
    for(String p : parts)
      s = s + p + ",";
    return s;
  }

  // not reported: a StringBuilder
  public static String joinBuilder(String[] parts)
  {
    StringBuilder sb = new StringBuilder();
    for(String p : parts)
      sb.append(p).append(',');
    return sb.toString();
  }

  // F9: insertion at the front of a StringBuilder
  public static String reverseJoin(String[] parts)
  {
    StringBuilder sb = new StringBuilder();
    for(String p : parts)
      sb.insert(0, p);
    return sb.toString();
  }

  // F7: toString of a growing builder per item
  public static int scan(String text)
  {
    StringBuilder sb = new StringBuilder();
    int hits = 0;
    for(int i = 0; i < text.length(); i++)
    {
      sb.append(text.charAt(i));
      if(sb.toString().endsWith("ab"))
        hits++;
    }
    return hits;
  }

  // F6: a search of a string the loop does not change, per item
  public static int count(String hay, String[] needles)
  {
    int n = 0;
    for(String k : needles)
      if(hay.indexOf(k) >= 0)
        n++;
    return n;
  }

  // F9: StringBuilder.replace moves the rest of the buffer, even for a
  // replacement of the same length
  public static String mask(StringBuilder sb, int[] at)
  {
    for(int j : at)
      sb.replace(j, j + 1, "*");
    return sb.toString();
  }
}
